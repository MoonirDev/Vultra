#pragma once

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>

#include "vultra/translate/gpu_checksum.hpp"
#include "proxy_counters.hpp"

#include <atomic>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <future>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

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

inline const GUID& ShaderHashGuid() {
    static const GUID guid = {
        0x5f2a7c91, 0x4b3e, 0x4a8d,
        {0x9c, 0x1e, 0x6b, 0x2f, 0x7a, 0x0d, 0x8e, 0x31}};
    return guid;
}

inline void RememberShaderHash(ID3D11DeviceChild* shader, uint64_t hash, bool vertex) {
    if (shader == nullptr) return;
    if (hash == 0) {
        std::lock_guard<std::mutex> lock(ShaderHashMutex());
        if (vertex) {
            VertexShaderHashes().erase(shader);
        } else {
            PixelShaderHashes().erase(shader);
        }
        return;
    }
    shader->SetPrivateData(ShaderHashGuid(), sizeof(hash), &hash);
    std::lock_guard<std::mutex> lock(ShaderHashMutex());
    if (vertex) {
        VertexShaderHashes()[shader] = hash;
    } else {
        PixelShaderHashes()[shader] = hash;
    }
}

inline uint64_t LookupShaderHash(ID3D11DeviceChild* shader, bool vertex) {
    if (shader == nullptr) return 0;
    uint64_t stored = 0;
    UINT stored_size = sizeof(stored);
    if (SUCCEEDED(shader->GetPrivateData(ShaderHashGuid(), &stored_size,
                                          &stored)) &&
        stored_size == sizeof(stored)) {
        return stored;
    }
    std::lock_guard<std::mutex> lock(ShaderHashMutex());
    const auto& hashes = vertex ? VertexShaderHashes() : PixelShaderHashes();
    const auto found = hashes.find(shader);
    return found == hashes.end() ? 0 : found->second;
}

struct CapturedInputElement {
    char semantic[32] = {};
    UINT semantic_index = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    UINT slot = 0;
    UINT offset = 0;
    D3D11_INPUT_CLASSIFICATION classification = D3D11_INPUT_PER_VERTEX_DATA;
    UINT instance_step = 0;
};

inline std::unordered_map<const void*, std::vector<CapturedInputElement>>& InputLayouts() {
    static std::unordered_map<const void*, std::vector<CapturedInputElement>> layouts;
    return layouts;
}

inline void RememberInputLayout(const void* layout, const D3D11_INPUT_ELEMENT_DESC* desc,
                                UINT count) {
    if (layout == nullptr || desc == nullptr || count == 0 || count > 32) return;
    std::vector<CapturedInputElement> elements;
    elements.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        CapturedInputElement element;
        if (desc[i].SemanticName != nullptr) {
            std::snprintf(element.semantic, sizeof(element.semantic), "%s",
                          desc[i].SemanticName);
        }
        element.semantic_index = desc[i].SemanticIndex;
        element.format = desc[i].Format;
        element.slot = desc[i].InputSlot;
        element.offset = desc[i].AlignedByteOffset;
        element.classification = desc[i].InputSlotClass;
        element.instance_step = desc[i].InstanceDataStepRate;
        elements.push_back(element);
    }
    std::lock_guard<std::mutex> lock(ShaderHashMutex());
    InputLayouts()[layout] = std::move(elements);
}

inline std::vector<CapturedInputElement> LookupInputLayout(const void* layout) {
    if (layout == nullptr) return {};
    std::lock_guard<std::mutex> lock(ShaderHashMutex());
    const auto found = InputLayouts().find(layout);
    return found == InputLayouts().end() ? std::vector<CapturedInputElement>{} : found->second;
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

// CreateDirectoryW does not create intermediate components, and capture
// directories are often nested under a base that does not exist yet.
inline bool EnsureDirectoryExists(const wchar_t* path) {
    if (path == nullptr || path[0] == 0) return false;
    const std::wstring full(path);
    for (size_t i = 1; i <= full.size(); ++i) {
        if (i != full.size() && full[i] != L'\\' && full[i] != L'/') continue;
        const std::wstring prefix = full.substr(0, i);
        if (prefix.size() == 2 && prefix[1] == L':') continue;
        CreateDirectoryW(prefix.c_str(), nullptr);
    }
    return GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES;
}

inline uint64_t CaptureDxbc(const char* stage, const void* data, SIZE_T size) {
    if (data == nullptr || size == 0) return 0;
    wchar_t directory[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_DXBC_CAPTURE_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return 0;
    if (!EnsureDirectoryExists(directory)) return 0;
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

inline bool WriteRawFile(const std::wstring& path, const void* data, size_t size) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = size == 0 ||
                    (::WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr) != FALSE &&
                     written == size);
    CloseHandle(file);
    return ok;
}

struct CapturedVertexBuffer {
    UINT slot = 0;
    UINT stride = 0;
    UINT offset = 0;
    uint64_t bytes = 0;
};

inline std::mutex& FrameIdMutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::unordered_map<const void*, uint32_t>& FrameRenderTargetIds() {
    static std::unordered_map<const void*, uint32_t> ids;
    return ids;
}

inline std::unordered_map<const void*, uint32_t>& FrameResourceIds() {
    static std::unordered_map<const void*, uint32_t> ids;
    return ids;
}

// Stable within one capture process. The proxy assigns an ID the first time it
// sees an RTV/resource and reuses it for every event and draw manifest.
inline uint32_t RenderTargetId(ID3D11RenderTargetView* rtv) {
    if (rtv == nullptr) return 0;
    std::lock_guard<std::mutex> lock(FrameIdMutex());
    auto& ids = FrameRenderTargetIds();
    const auto found = ids.find(rtv);
    if (found != ids.end()) return found->second;
    static uint32_t next = 1;
    const uint32_t id = next++;
    ids.emplace(rtv, id);
    return id;
}

inline uint32_t ResourceId(ID3D11Resource* resource) {
    if (resource == nullptr) return 0;
    std::lock_guard<std::mutex> lock(FrameIdMutex());
    auto& ids = FrameResourceIds();
    const auto found = ids.find(resource);
    if (found != ids.end()) return found->second;
    static uint32_t next = 1;
    const uint32_t id = next++;
    ids.emplace(resource, id);
    return id;
}

struct CapturedRTVSlot {
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t samples = 0;
    uint32_t layers = 1;
    uint32_t rtv_id = 0;
    uint32_t resource_id = 0;
    bool ok = false;
};

struct FullDrawState {
    bool active = false;
    std::wstring directory;
    uint32_t ordinal = 0;
    bool indexed = false;
    UINT index_count = 0;
    UINT start_index = 0;
    INT base_vertex = 0;
    UINT vertex_count = 0;
    UINT start_vertex = 0;
    UINT instance_count = 1;
    UINT start_instance = 0;
    bool instanced = false;
    bool indirect = false;
    uint32_t indirect_bytes = 0;
    UINT stride = 0;
    UINT vb_offset = 0;
    DXGI_FORMAT ib_format = DXGI_FORMAT_UNKNOWN;
    UINT ib_offset = 0;
    uint64_t vb_bytes = 0;
    uint64_t ib_bytes = 0;
    std::vector<CapturedVertexBuffer> vertex_buffers;
    std::vector<CapturedInputElement> input_elements;
    D3D11_VIEWPORT viewport{};
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    DXGI_FORMAT rtv_format = DXGI_FORMAT_UNKNOWN;
    uint32_t rtv_width = 0;
    uint32_t rtv_height = 0;
    uint32_t rtv_samples = 0;
    uint32_t rtv_layers = 1;
    bool rtv_ok = false;
    uint32_t rtv_id = 0;
    uint32_t rtv_resource_id = 0;
    uint32_t rtv_count = 0;
    std::vector<CapturedRTVSlot> rtv_slots;
    // D3D can skip a draw when predication is active and false.
    uint32_t predication = 0;
    uint32_t predication_value = 1;
    // Occlusion samples that passed while the captured draw executed; the
    // sentinel means the optional measurement was not requested.
    uint64_t occlusion_samples = 0xFFFFFFFFFFFFFFFFull;
    bool blend_enable = false;
    uint32_t blend_write_mask = D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_BLEND src_blend = D3D11_BLEND_ONE;
    D3D11_BLEND dest_blend = D3D11_BLEND_ZERO;
    D3D11_BLEND_OP blend_op = D3D11_BLEND_OP_ADD;
    D3D11_BLEND src_blend_alpha = D3D11_BLEND_ONE;
    D3D11_BLEND dest_blend_alpha = D3D11_BLEND_ZERO;
    D3D11_BLEND_OP blend_op_alpha = D3D11_BLEND_OP_ADD;
    bool independent_blend = false;
    bool blend1_enable = false;
    uint32_t blend1_write_mask = D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_BLEND src_blend1 = D3D11_BLEND_ONE;
    D3D11_BLEND dest_blend1 = D3D11_BLEND_ZERO;
    D3D11_BLEND_OP blend_op1 = D3D11_BLEND_OP_ADD;
    D3D11_BLEND src_blend_alpha1 = D3D11_BLEND_ONE;
    D3D11_BLEND dest_blend_alpha1 = D3D11_BLEND_ZERO;
    D3D11_BLEND_OP blend_op_alpha1 = D3D11_BLEND_OP_ADD;
    FLOAT blend_factor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    uint32_t om_sample_mask = 0xFFFFFFFFu;
    bool depth_enable = false;
    bool depth_write = false;
    D3D11_COMPARISON_FUNC depth_func = D3D11_COMPARISON_ALWAYS;
    bool dsv_ok = false;
    DXGI_FORMAT depth_format = DXGI_FORMAT_UNKNOWN;
    uint32_t depth_width = 0;
    uint32_t depth_height = 0;
    uint32_t depth_samples = 0;
    bool depth_read_only = false;
    bool stencil_read_only = false;
    uint32_t depth_mip_slice = 0;
    bool stencil_enable = false;
    uint32_t stencil_read_mask = 0xFF;
    uint32_t stencil_write_mask = 0xFF;
    uint32_t stencil_ref = 0;
    D3D11_COMPARISON_FUNC front_stencil_func = D3D11_COMPARISON_ALWAYS;
    D3D11_STENCIL_OP front_stencil_pass_op = D3D11_STENCIL_OP_KEEP;
    D3D11_STENCIL_OP front_stencil_fail_op = D3D11_STENCIL_OP_KEEP;
    D3D11_STENCIL_OP front_stencil_depth_fail_op = D3D11_STENCIL_OP_KEEP;
    D3D11_COMPARISON_FUNC back_stencil_func = D3D11_COMPARISON_ALWAYS;
    D3D11_STENCIL_OP back_stencil_pass_op = D3D11_STENCIL_OP_KEEP;
    D3D11_STENCIL_OP back_stencil_fail_op = D3D11_STENCIL_OP_KEEP;
    D3D11_STENCIL_OP back_stencil_depth_fail_op = D3D11_STENCIL_OP_KEEP;
    D3D11_FILL_MODE fill_mode = D3D11_FILL_SOLID;
    D3D11_CULL_MODE cull_mode = D3D11_CULL_NONE;
    bool front_counter_clockwise = false;
    int32_t depth_bias = 0;
    float slope_scaled_depth_bias = 0.0f;
    float depth_bias_clamp = 0.0f;
    bool scissor_enable = false;
    D3D11_RECT scissor_rect{};
    bool texture_ok = false;
    UINT texture_width = 0;
    UINT texture_height = 0;
    DXGI_FORMAT texture_format = DXGI_FORMAT_UNKNOWN;
    UINT texture_mips = 0;
    UINT texture_srv_most_detailed_mip = 0;
    UINT texture_srv_mips = 0;
    bool sampler_ok = false;
    D3D11_FILTER sampler_filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    D3D11_TEXTURE_ADDRESS_MODE sampler_address_u = D3D11_TEXTURE_ADDRESS_CLAMP;
    D3D11_TEXTURE_ADDRESS_MODE sampler_address_v = D3D11_TEXTURE_ADDRESS_CLAMP;
    D3D11_TEXTURE_ADDRESS_MODE sampler_address_w = D3D11_TEXTURE_ADDRESS_CLAMP;
    UINT sampler_max_anisotropy = 1;
    FLOAT sampler_min_lod = 0.0f;
    FLOAT sampler_max_lod = 0.0f;
    uint64_t vs_hash = 0;
    uint64_t ps_hash = 0;
    uint64_t vs_cb_bytes[8] = {};
    uint64_t ps_cb_bytes[8] = {};
};

inline FullDrawState g_full_draw;

inline bool CaptureBuffer(ID3D11DeviceContext* context, ID3D11Buffer* buffer, UINT offset,
                          const std::wstring& path, uint64_t* bytes) {
    if (buffer == nullptr || context == nullptr) return false;
    D3D11_BUFFER_DESC desc{};
    buffer->GetDesc(&desc);
    if (desc.ByteWidth <= offset) return false;
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (device == nullptr) return false;
    D3D11_BUFFER_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;
    ID3D11Buffer* staging = nullptr;
    bool ok = SUCCEEDED(device->CreateBuffer(&staging_desc, nullptr, &staging)) && staging != nullptr;
    if (ok) {
        context->CopyResource(staging, buffer);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ok = SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
        if (ok) {
            const auto* data = static_cast<const uint8_t*>(mapped.pData) + offset;
            *bytes = desc.ByteWidth - offset;
            ok = WriteRawFile(path, data, static_cast<size_t>(*bytes));
            context->Unmap(staging, 0);
        }
    }
    if (staging) staging->Release();
    device->Release();
    return ok;
}

inline bool ReadBufferBytes(ID3D11DeviceContext* context, ID3D11Buffer* buffer,
                            UINT offset, UINT bytes,
                            std::vector<uint8_t>* data) {
    if (buffer == nullptr || context == nullptr || data == nullptr) return false;
    D3D11_BUFFER_DESC desc{};
    buffer->GetDesc(&desc);
    if (desc.ByteWidth < offset || desc.ByteWidth - offset < bytes) {
        return false;
    }
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (device == nullptr) return false;
    D3D11_BUFFER_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;
    ID3D11Buffer* staging = nullptr;
    bool ok = SUCCEEDED(device->CreateBuffer(&staging_desc, nullptr, &staging)) &&
              staging != nullptr;
    if (ok) {
        context->CopyResource(staging, buffer);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ok = SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
        if (ok) {
            const auto* source =
                static_cast<const uint8_t*>(mapped.pData) + offset;
            data->assign(source, source + bytes);
            context->Unmap(staging, 0);
        }
    }
    if (staging) staging->Release();
    device->Release();
    return ok;
}

inline uint32_t DepthBytesPerPixel(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
        return 4;
    case DXGI_FORMAT_D16_UNORM:
        return 2;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        return 8;
    default:
        return 0;
    }
}

inline bool CaptureDepthStencil(ID3D11DeviceContext* context, const std::wstring& path,
                                FullDrawState* state, bool update_state) {
    if (context == nullptr || state == nullptr) return false;
    ID3D11DepthStencilView* dsv = nullptr;
    context->OMGetRenderTargets(0, nullptr, &dsv);
    if (dsv == nullptr) return false;
    D3D11_DEPTH_STENCIL_VIEW_DESC dsv_desc{};
    dsv->GetDesc(&dsv_desc);
    const bool is_2d = dsv_desc.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D;
    const bool is_array_slice =
        dsv_desc.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY &&
        dsv_desc.Texture2DArray.ArraySize == 1 &&
        dsv_desc.Texture2DArray.FirstArraySlice == 0;
    if (!is_2d && !is_array_slice) {
        char probe[256] = {};
        std::snprintf(probe, sizeof(probe),
                      "unsupported view_dimension=%u format=%u array_size=%u slice=%u "
                      "mip=%u samples=%u\n",
                      static_cast<unsigned>(dsv_desc.ViewDimension),
                      static_cast<unsigned>(dsv_desc.Format),
                      dsv_desc.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY
                          ? dsv_desc.Texture2DArray.ArraySize
                          : 0u,
                      dsv_desc.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY
                          ? dsv_desc.Texture2DArray.FirstArraySlice
                          : 0u,
                      0u, 0u);
        WriteRawFile(std::wstring(state->directory) + L"\\depth_probe.txt", probe,
                     std::strlen(probe));
        dsv->Release();
        return false;
    }
    ID3D11Resource* resource = nullptr;
    dsv->GetResource(&resource);
    ID3D11Texture2D* texture = nullptr;
    if (resource != nullptr) {
        resource->QueryInterface(IID_PPV_ARGS(&texture));
    }
    if (texture == nullptr) {
        if (resource != nullptr) resource->Release();
        dsv->Release();
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    const DXGI_FORMAT format = dsv_desc.Format;
    const uint32_t bpp = DepthBytesPerPixel(format);
    const UINT mip_slice =
        is_2d ? dsv_desc.Texture2D.MipSlice : dsv_desc.Texture2DArray.MipSlice;
    if (bpp == 0 || desc.Width == 0 || desc.Height == 0 ||
        desc.SampleDesc.Count > 1 || (is_2d && desc.ArraySize != 1) ||
        (!is_array_slice && desc.ArraySize != 1) || desc.Width > 8192 ||
        desc.Height > 8192 || mip_slice != 0) {
        texture->Release();
        resource->Release();
        dsv->Release();
        return false;
    }
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    bool ok = device != nullptr;
    ID3D11Texture2D* staging = nullptr;
    if (ok) {
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.MiscFlags = 0;
        ok = SUCCEEDED(device->CreateTexture2D(&staging_desc, nullptr, &staging)) &&
             staging != nullptr;
    }
    if (ok) {
        context->CopyResource(staging, texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ok = SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
        if (ok) {
            const uint32_t row_bytes = desc.Width * bpp;
            std::vector<uint8_t> pixels(static_cast<size_t>(row_bytes) * desc.Height);
            for (uint32_t y = 0; y < desc.Height; ++y) {
                const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                                  static_cast<size_t>(y) * mapped.RowPitch;
                std::memcpy(pixels.data() + static_cast<size_t>(y) * row_bytes, row,
                            row_bytes);
            }
            context->Unmap(staging, 0);
            ok = WriteRawFile(path, pixels.data(), pixels.size());
        }
    }
    if (ok && update_state) {
        state->dsv_ok = true;
        state->depth_format = format;
        state->depth_width = desc.Width;
        state->depth_height = desc.Height;
        state->depth_samples = desc.SampleDesc.Count;
        state->depth_read_only =
            (dsv_desc.Flags & D3D11_DSV_READ_ONLY_DEPTH) != 0;
        state->stencil_read_only =
            (dsv_desc.Flags & D3D11_DSV_READ_ONLY_STENCIL) != 0;
        state->depth_mip_slice = dsv_desc.Texture2D.MipSlice;
        ID3D11BlendState* blend = nullptr;
        FLOAT blend_factor[4] = {};
        UINT sample_mask = 0xFFFFFFFFu;
        context->OMGetBlendState(&blend, blend_factor, &sample_mask);
        if (blend != nullptr) blend->Release();
        char probe[256] = {};
        std::snprintf(probe, sizeof(probe),
                      "format=%u width=%u height=%u samples=%u array=%u "
                      "read_only_depth=%d read_only_stencil=%d sample_mask=%u "
                      "mip_slice=%u\n",
                      static_cast<unsigned>(format), desc.Width, desc.Height,
                      desc.SampleDesc.Count, desc.ArraySize,
                      state->depth_read_only ? 1 : 0,
                      state->stencil_read_only ? 1 : 0, sample_mask,
                      state->depth_mip_slice);
        WriteRawFile(state->directory + L"\\depth_probe.txt", probe, std::strlen(probe));
    }
    if (staging) staging->Release();
    if (device) device->Release();
    texture->Release();
    resource->Release();
    dsv->Release();
    return ok;
}

inline bool CaptureRTVView(ID3D11DeviceContext* context,
                           ID3D11RenderTargetView* rtv,
                           const std::wstring& path,
                           const std::wstring& probe_path,
                           CapturedRTVSlot* out) {
    if (context == nullptr || rtv == nullptr || out == nullptr) return false;
    D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
    rtv->GetDesc(&rtv_desc);
    ID3D11Resource* resource = nullptr;
    rtv->GetResource(&resource);
    ID3D11Texture2D* texture = nullptr;
    if (resource != nullptr) resource->QueryInterface(IID_PPV_ARGS(&texture));
    if (texture == nullptr) {
        if (resource != nullptr) resource->Release();
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    const DXGI_FORMAT format = rtv_desc.Format;
    {
        char probe[256] = {};
        std::snprintf(probe, sizeof(probe),
                      "texture_format=%u rtv_format=%u width=%u height=%u samples=%u "
                      "bind=0x%x misc=0x%x view=%u slice=%u mip=%u\n",
                      static_cast<unsigned>(desc.Format),
                      static_cast<unsigned>(format), desc.Width, desc.Height,
                      desc.SampleDesc.Count, static_cast<unsigned>(desc.BindFlags),
                      static_cast<unsigned>(desc.MiscFlags),
                      static_cast<unsigned>(rtv_desc.ViewDimension),
                      static_cast<unsigned>(
                          rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                              ? rtv_desc.Texture2DArray.FirstArraySlice
                              : 0u),
                      static_cast<unsigned>(
                          rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                              ? rtv_desc.Texture2DArray.MipSlice
                              : (rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D
                                     ? rtv_desc.Texture2D.MipSlice
                                     : 0u)));
        WriteRawFile(probe_path, probe, std::strlen(probe));
    }
    const bool supported =
        format == DXGI_FORMAT_R8G8B8A8_UNORM ||
        format == DXGI_FORMAT_B8G8R8A8_UNORM ||
        format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
        format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
        format == DXGI_FORMAT_R11G11B10_FLOAT ||
        format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    uint32_t bytes_per_pixel = 4;
    if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) bytes_per_pixel = 8;
    uint32_t slice = 0;
    uint32_t layer_count = 1;
    // A render target can address a single mip; the captured image must be
    // that mip's extent, not mip 0.
    uint32_t mip = 0;
    if (rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) {
        mip = rtv_desc.Texture2DArray.MipSlice;
    } else if (rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) {
        mip = rtv_desc.Texture2D.MipSlice;
    }
    if (mip >= desc.MipLevels) {
        texture->Release();
        resource->Release();
        return false;
    }
    const uint32_t mip_width = (std::max)(1u, desc.Width >> mip);
    const uint32_t mip_height = (std::max)(1u, desc.Height >> mip);
    if (rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) {
        // One or more faces of a cube (or array slices): the replay targets
        // them as a plain 2D image and compares every captured layer.
        if (rtv_desc.Texture2DArray.ArraySize == 0 ||
            rtv_desc.Texture2DArray.ArraySize > 16 ||
            desc.SampleDesc.Count != 1) {
            texture->Release();
            resource->Release();
            return false;
        }
        slice = rtv_desc.Texture2DArray.FirstArraySlice;
        layer_count = rtv_desc.Texture2DArray.ArraySize;
        if (slice >= desc.ArraySize || slice + layer_count > desc.ArraySize) {
            texture->Release();
            resource->Release();
            return false;
        }
    } else if (rtv_desc.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D &&
               rtv_desc.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2DMS) {
        texture->Release();
        resource->Release();
        return false;
    }
    if (!supported) {
        texture->Release();
        resource->Release();
        return false;
    }
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (device == nullptr) {
        texture->Release();
        resource->Release();
        return false;
    }
    ID3D11Texture2D* resolved = nullptr;
    ID3D11Texture2D* staging = nullptr;
    ID3D11Texture2D* source = texture;
    bool ok = true;
    if (desc.SampleDesc.Count > 1) {
        D3D11_TEXTURE2D_DESC resolve_desc = desc;
        resolve_desc.Format = format;
        resolve_desc.Usage = D3D11_USAGE_DEFAULT;
        resolve_desc.BindFlags = 0;
        resolve_desc.CPUAccessFlags = 0;
        resolve_desc.MiscFlags = 0;
        resolve_desc.SampleDesc.Count = 1;
        resolve_desc.SampleDesc.Quality = 0;
        ok = SUCCEEDED(device->CreateTexture2D(&resolve_desc, nullptr, &resolved)) &&
             resolved != nullptr;
        if (ok) {
            context->ResolveSubresource(resolved, 0, texture, 0, format);
            source = resolved;
        }
    }
    if (ok) {
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.Format = format;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.MiscFlags = 0;
        staging_desc.SampleDesc.Count = 1;
        staging_desc.SampleDesc.Quality = 0;
        ok = SUCCEEDED(device->CreateTexture2D(&staging_desc, nullptr, &staging)) &&
             staging != nullptr;
    }
    if (ok) {
        // Copy the exact subresources into staging, one layer at a time, so
        // the readback cannot pick up another slice and every captured layer
        // is filled.
        for (uint32_t layer = 0; layer < layer_count; ++layer) {
            const UINT source_subresource =
                resolved != nullptr ? 0u : mip + (slice + layer) * desc.MipLevels;
            context->CopySubresourceRegion(staging, layer, 0, 0, 0, source,
                                           source_subresource, nullptr);
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ok = SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
        if (ok) {
            const size_t row_bytes = static_cast<size_t>(mip_width) * bytes_per_pixel;
            const size_t layer_bytes = static_cast<size_t>(mip_height) * row_bytes;
            std::vector<uint8_t> pixels(layer_bytes * layer_count);
            for (uint32_t layer = 0; layer < layer_count; ++layer) {
                const auto* slice_data = static_cast<const uint8_t*>(mapped.pData) +
                                         static_cast<size_t>(layer) * mapped.DepthPitch;
                for (UINT y = 0; y < mip_height; ++y) {
                    const auto* row = slice_data + static_cast<size_t>(y) * mapped.RowPitch;
                    std::memcpy(pixels.data() + layer * layer_bytes +
                                    static_cast<size_t>(y) * row_bytes,
                                row, row_bytes);
                }
            }
            ok = WriteRawFile(path, pixels.data(), pixels.size());
            context->Unmap(staging, mip);
            out->format = format;
            out->width = mip_width;
            out->height = mip_height;
            // The staging copy is single-sample: an MSAA target is resolved
            // before it is read, so replay sees the resolved image.
            out->samples = 1;
            out->layers = layer_count;
            out->ok = ok;
        }
    }
    if (staging) staging->Release();
    if (resolved) resolved->Release();
    device->Release();
    texture->Release();
    resource->Release();
    return ok;
}

inline bool CaptureRTVSlot(ID3D11DeviceContext* context, uint32_t slot,
                           const std::wstring& path,
                           const std::wstring& probe_path,
                           CapturedRTVSlot* out) {
    if (context == nullptr || out == nullptr ||
        slot >= D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT) {
        return false;
    }
    ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, &dsv);
    if (dsv != nullptr) dsv->Release();
    ID3D11RenderTargetView* rtv = views[slot];
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (i != slot && views[i] != nullptr) views[i]->Release();
    }
    if (rtv == nullptr) {
        const char* text = "no_render_target\n";
        WriteRawFile(probe_path, text, std::strlen(text));
        return false;
    }
    const bool ok = CaptureRTVView(context, rtv, path, probe_path, out);
    out->rtv_id = RenderTargetId(rtv);
    ID3D11Resource* resource = nullptr;
    rtv->GetResource(&resource);
    if (resource != nullptr) {
        out->resource_id = ResourceId(resource);
        resource->Release();
    }
    rtv->Release();
    return ok;
}

inline uint32_t MrtCaptureCount() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_MRT", text, 8);
    if (length == 0 || length >= 8) return 0;
    wchar_t* end = nullptr;
    const unsigned long value = wcstoul(text, &end, 0);
    if (end == text || *end != 0 || value == 0) return 0;
    if (value == 1) return 2;
    if (value >= 2 && value <= 4) return value;
    return 0;
}

inline void CaptureRTVs(ID3D11DeviceContext* context, FullDrawState* state,
                        bool before) {
    if (state == nullptr) return;
    uint32_t requested = MrtCaptureCount();
    if (requested == 0) requested = 1;
    if (requested > 4) requested = 4;
    state->rtv_slots.assign(requested, CapturedRTVSlot{});
    state->rtv_count = 0;
    for (uint32_t slot = 0; slot < requested; ++slot) {
        std::wstring filename;
        std::wstring probe;
        if (slot == 0) {
            filename = before ? L"\\rtv_before.bin" : L"\\rtv_after.bin";
            probe = L"\\rtv_probe.txt";
        } else {
            filename = L"\\rtv" + std::to_wstring(slot) +
                       (before ? L"_before.bin" : L"_after.bin");
            probe = L"\\rtv" + std::to_wstring(slot) + L"_probe.txt";
        }
        const bool ok = CaptureRTVSlot(
            context, slot, std::wstring(state->directory) + filename,
            std::wstring(state->directory) + probe, &state->rtv_slots[slot]);
        if (!ok && slot > 0) break;
        state->rtv_count = slot + 1;
        if (slot == 0) {
            state->rtv_format = state->rtv_slots[0].format;
            state->rtv_width = state->rtv_slots[0].width;
            state->rtv_height = state->rtv_slots[0].height;
            state->rtv_samples = state->rtv_slots[0].samples;
            state->rtv_layers = state->rtv_slots[0].layers;
            state->rtv_id = state->rtv_slots[0].rtv_id;
            state->rtv_resource_id = state->rtv_slots[0].resource_id;
            state->rtv_ok = state->rtv_slots[0].ok;
        }
        if (requested == 1) break;
    }
}

inline bool TextureMipLayout(DXGI_FORMAT format, uint32_t width, uint32_t height,
                             uint32_t* row_bytes, uint32_t* rows) {
    if (width == 0 || height == 0) return false;
    switch (format) {
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC4_UNORM:
    case DXGI_FORMAT_BC4_SNORM:
        *row_bytes = ((width + 3) / 4) * 8;
        *rows = (height + 3) / 4;
        return true;
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC5_UNORM:
    case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC6H_UF16:
    case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_UNORM:
    case DXGI_FORMAT_BC7_UNORM_SRGB:
        *row_bytes = ((width + 3) / 4) * 16;
        *rows = (height + 3) / 4;
        return true;
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_UINT:
    case DXGI_FORMAT_A8_UNORM:
        *row_bytes = width;
        *rows = height;
        return true;
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8_UINT:
        *row_bytes = width * 2;
        *rows = height;
        return true;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_UINT:
        *row_bytes = width * 4;
        *rows = height;
        return true;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
        *row_bytes = width * 8;
        *rows = height;
        return true;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
        *row_bytes = width * 16;
        *rows = height;
        return true;
    default:
        return false;
    }
}

struct CapturedTextureData {
    std::vector<uint8_t> pixels;
    std::vector<uint8_t> chain;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mips = 0;
    uint32_t srv_most = 0;
    uint32_t srv_mips = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

inline bool ReadTextureData(ID3D11DeviceContext* context, ID3D11ShaderResourceView* srv,
                            CapturedTextureData* out) {
    if (srv == nullptr || context == nullptr || out == nullptr) return false;
    *out = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv->GetDesc(&srv_desc);
    uint32_t srv_most = 0;
    uint32_t srv_mips = 0;
    bool is_3d = false;
    bool is_cube = false;
    switch (srv_desc.ViewDimension) {
    case D3D11_SRV_DIMENSION_TEXTURE2D:
        srv_most = srv_desc.Texture2D.MostDetailedMip;
        srv_mips = srv_desc.Texture2D.MipLevels;
        break;
    case D3D11_SRV_DIMENSION_TEXTURE2DARRAY:
        srv_most = srv_desc.Texture2DArray.MostDetailedMip;
        srv_mips = srv_desc.Texture2DArray.MipLevels;
        break;
    case D3D11_SRV_DIMENSION_TEXTURECUBE:
        is_cube = true;
        srv_most = srv_desc.TextureCube.MostDetailedMip;
        srv_mips = srv_desc.TextureCube.MipLevels;
        break;
    case D3D11_SRV_DIMENSION_TEXTURE3D:
        is_3d = true;
        srv_most = srv_desc.Texture3D.MostDetailedMip;
        srv_mips = srv_desc.Texture3D.MipLevels;
        break;
    default:
        return false;
    }
    ID3D11Resource* resource = nullptr;
    srv->GetResource(&resource);
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (resource == nullptr || device == nullptr) {
        if (resource != nullptr) resource->Release();
        if (device != nullptr) device->Release();
        return false;
    }
    const DXGI_FORMAT srv_format = srv_desc.Format;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mips = 0;
    uint32_t layers = 1;
    uint32_t depth = 1;
    bool ok = false;
    std::vector<uint8_t> pixels;
    std::vector<uint8_t> chain;
    // Each mapped mip is copied slice by slice: a 2D array slice, a cube face
    // or a 3D depth slice, all tightly packed as [mip][slice][row].
    if (is_3d) {
        ID3D11Texture3D* texture = nullptr;
        resource->QueryInterface(IID_PPV_ARGS(&texture));
        if (texture != nullptr) {
            D3D11_TEXTURE3D_DESC desc{};
            texture->GetDesc(&desc);
            width = desc.Width;
            height = desc.Height;
            mips = desc.MipLevels;
            depth = desc.Depth;
            uint32_t row_bytes = 0;
            uint32_t rows = 0;
            ok = width > 0 && height > 0 && width <= 8192 && height <= 8192 &&
                 mips > 0 && depth > 0 &&
                 TextureMipLayout(srv_format, width, height, &row_bytes, &rows);
            D3D11_TEXTURE3D_DESC staging_desc = desc;
            staging_desc.Usage = D3D11_USAGE_STAGING;
            staging_desc.BindFlags = 0;
            staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging_desc.MiscFlags = 0;
            ID3D11Texture3D* staging = nullptr;
            if (ok) {
                ok = SUCCEEDED(device->CreateTexture3D(&staging_desc, nullptr, &staging)) &&
                     staging != nullptr;
            }
            if (ok) {
                context->CopyResource(staging, texture);
                for (uint32_t mip = 0; mip < mips && ok; ++mip) {
                    const uint32_t mip_width = (std::max)(1u, width >> mip);
                    const uint32_t mip_height = (std::max)(1u, height >> mip);
                    const uint32_t mip_depth = (std::max)(1u, depth >> mip);
                    uint32_t mip_row_bytes = 0;
                    uint32_t mip_rows = 0;
                    if (!TextureMipLayout(srv_format, mip_width, mip_height,
                                          &mip_row_bytes, &mip_rows)) {
                        ok = false;
                        break;
                    }
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    if (FAILED(context->Map(staging, mip, D3D11_MAP_READ, 0, &mapped))) {
                        ok = false;
                        break;
                    }
                    std::vector<uint8_t> mip_pixels(static_cast<size_t>(mip_row_bytes) *
                                                   mip_rows * mip_depth);
                    for (uint32_t slice = 0; slice < mip_depth; ++slice) {
                        const auto* source_slice =
                            static_cast<const uint8_t*>(mapped.pData) +
                            static_cast<size_t>(slice) * mapped.DepthPitch;
                        for (uint32_t y = 0; y < mip_rows; ++y) {
                            std::memcpy(
                                mip_pixels.data() +
                                    (static_cast<size_t>(slice) * mip_rows + y) *
                                        mip_row_bytes,
                                source_slice + static_cast<size_t>(y) * mapped.RowPitch,
                                mip_row_bytes);
                        }
                    }
                    context->Unmap(staging, mip);
                    if (mip == 0) pixels = mip_pixels;
                    if (chain.size() + mip_pixels.size() > 64u * 1024u * 1024u) {
                        ok = false;
                        break;
                    }
                    chain.insert(chain.end(), mip_pixels.begin(), mip_pixels.end());
                }
            }
            if (staging != nullptr) staging->Release();
            texture->Release();
        }
    } else {
        ID3D11Texture2D* texture = nullptr;
        resource->QueryInterface(IID_PPV_ARGS(&texture));
        if (texture != nullptr) {
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            width = desc.Width;
            height = desc.Height;
            mips = desc.MipLevels;
            layers = is_cube ? 6u : desc.ArraySize;
            uint32_t row_bytes = 0;
            uint32_t rows = 0;
            ok = desc.SampleDesc.Count == 1 && width > 0 && height > 0 &&
                 width <= 8192 && height <= 8192 && mips > 0 && layers > 0 &&
                 (!is_cube || desc.ArraySize == 6) &&
                 (srv_desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D ||
                  desc.ArraySize == 1) &&
                 TextureMipLayout(srv_format, width, height, &row_bytes, &rows);
            D3D11_TEXTURE2D_DESC staging_desc = desc;
            staging_desc.Usage = D3D11_USAGE_STAGING;
            staging_desc.BindFlags = 0;
            staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging_desc.MiscFlags = 0;
            ID3D11Texture2D* staging = nullptr;
            if (ok) {
                ok = SUCCEEDED(device->CreateTexture2D(&staging_desc, nullptr, &staging)) &&
                     staging != nullptr;
            }
            if (ok) {
                context->CopyResource(staging, texture);
                for (uint32_t mip = 0; mip < mips && ok; ++mip) {
                    const uint32_t mip_width = (std::max)(1u, width >> mip);
                    const uint32_t mip_height = (std::max)(1u, height >> mip);
                    uint32_t mip_row_bytes = 0;
                    uint32_t mip_rows = 0;
                    if (!TextureMipLayout(srv_format, mip_width, mip_height,
                                          &mip_row_bytes, &mip_rows)) {
                        ok = false;
                        break;
                    }
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    if (FAILED(context->Map(staging, mip, D3D11_MAP_READ, 0, &mapped))) {
                        ok = false;
                        break;
                    }
                    std::vector<uint8_t> mip_pixels(static_cast<size_t>(mip_row_bytes) *
                                                   mip_rows * layers);
                    for (uint32_t slice = 0; slice < layers; ++slice) {
                        const auto* source_slice =
                            static_cast<const uint8_t*>(mapped.pData) +
                            static_cast<size_t>(slice) * mapped.DepthPitch;
                        for (uint32_t y = 0; y < mip_rows; ++y) {
                            std::memcpy(
                                mip_pixels.data() +
                                    (static_cast<size_t>(slice) * mip_rows + y) *
                                        mip_row_bytes,
                                source_slice + static_cast<size_t>(y) * mapped.RowPitch,
                                mip_row_bytes);
                        }
                    }
                    context->Unmap(staging, mip);
                    if (mip == 0) pixels = mip_pixels;
                    if (chain.size() + mip_pixels.size() > 64u * 1024u * 1024u) {
                        ok = false;
                        break;
                    }
                    chain.insert(chain.end(), mip_pixels.begin(), mip_pixels.end());
                }
            }
            if (staging != nullptr) staging->Release();
            texture->Release();
        }
    }
    device->Release();
    resource->Release();
    if (ok) {
        out->pixels = std::move(pixels);
        out->chain = std::move(chain);
        out->width = width;
        out->height = height;
        out->mips = mips;
        out->srv_most = srv_most;
        out->srv_mips = srv_mips;
        out->format = srv_format;
    }
    return ok;
}

inline bool CaptureTexture(ID3D11DeviceContext* context, ID3D11ShaderResourceView* srv,
                           const std::wstring& path, FullDrawState* state) {
    if (state == nullptr) return false;
    CapturedTextureData data;
    if (!ReadTextureData(context, srv, &data)) return false;
    if (!WriteRawFile(path, data.pixels.data(), data.pixels.size()) ||
        !WriteRawFile(state->directory + L"\\texture_chain.bin", data.chain.data(),
                      data.chain.size())) {
        return false;
    }
    state->texture_ok = true;
    state->texture_width = data.width;
    state->texture_height = data.height;
    state->texture_format = data.format;
    state->texture_mips = data.mips;
    state->texture_srv_most_detailed_mip = data.srv_most;
    state->texture_srv_mips = data.srv_mips;
    return true;
}

inline void CaptureTextureSlots(ID3D11DeviceContext* context, const std::wstring& directory) {
    if (context == nullptr) return;
    ID3D11ShaderResourceView* srvs[8] = {};
    context->PSGetShaderResources(0, 8, srvs);
    std::string text;
    for (uint32_t slot = 0; slot < 8; ++slot) {
        ID3D11ShaderResourceView* srv = srvs[slot];
        if (srv == nullptr) continue;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv->GetDesc(&srv_desc);
        ID3D11Resource* resource = nullptr;
        srv->GetResource(&resource);
        ID3D11Texture2D* texture = nullptr;
        if (resource != nullptr) resource->QueryInterface(IID_PPV_ARGS(&texture));
        D3D11_TEXTURE2D_DESC desc{};
        uint32_t volume_depth = 1;
        if (texture != nullptr) {
            texture->GetDesc(&desc);
        } else if (resource != nullptr) {
            // 3D textures do not expose ID3D11Texture2D.
            ID3D11Texture3D* texture3d = nullptr;
            if (SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&texture3d))) &&
                texture3d != nullptr) {
                D3D11_TEXTURE3D_DESC desc3d{};
                texture3d->GetDesc(&desc3d);
                desc.Width = desc3d.Width;
                desc.Height = desc3d.Height;
                desc.MipLevels = desc3d.MipLevels;
                desc.Format = desc3d.Format;
                desc.ArraySize = 1;
                desc.SampleDesc.Count = 1;
                volume_depth = desc3d.Depth;
                texture3d->Release();
            }
        }
        uint32_t srv_most = 0;
        uint32_t srv_mips = 0;
        switch (srv_desc.ViewDimension) {
        case D3D11_SRV_DIMENSION_TEXTURE2D:
            srv_most = srv_desc.Texture2D.MostDetailedMip;
            srv_mips = srv_desc.Texture2D.MipLevels;
            break;
        case D3D11_SRV_DIMENSION_TEXTURE2DARRAY:
            srv_most = srv_desc.Texture2DArray.MostDetailedMip;
            srv_mips = srv_desc.Texture2DArray.MipLevels;
            break;
        case D3D11_SRV_DIMENSION_TEXTURECUBE:
            srv_most = srv_desc.TextureCube.MostDetailedMip;
            srv_mips = srv_desc.TextureCube.MipLevels;
            break;
        case D3D11_SRV_DIMENSION_TEXTURE3D:
            srv_most = srv_desc.Texture3D.MostDetailedMip;
            srv_mips = srv_desc.Texture3D.MipLevels;
            break;
        default:
            break;
        }
        CapturedTextureData data;
        const bool ok = ReadTextureData(context, srv, &data);
        char line[320] = {};
        std::snprintf(
            line, sizeof(line),
            "slot=%u ok=%d format=%u width=%u height=%u mips=%u srv_most=%u srv_mips=%u "
            "dim=%u array=%u samples=%u depth=%u res=%llu",
            slot, ok ? 1 : 0, static_cast<unsigned>(srv_desc.Format), desc.Width,
            desc.Height, desc.MipLevels, srv_most, srv_mips,
            static_cast<unsigned>(srv_desc.ViewDimension), desc.ArraySize,
            desc.SampleDesc.Count, volume_depth,
            static_cast<unsigned long long>(resource != nullptr ? ResourceId(resource) : 0));
        text += line;
        if (ok) {
            wchar_t name[64] = {};
            std::swprintf(name, 64, L"\\texture_slot%u.bin", slot);
            wchar_t chain_name[64] = {};
            std::swprintf(chain_name, 64, L"\\texture_slot%u_chain.bin", slot);
            if (WriteRawFile(directory + name, data.pixels.data(), data.pixels.size()) &&
                WriteRawFile(directory + chain_name, data.chain.data(),
                             data.chain.size())) {
                char names[128] = {};
                std::snprintf(names, sizeof(names),
                              " file=texture_slot%u.bin chain=texture_slot%u_chain.bin",
                              slot, slot);
                text += names;
            }
        }
        text += "\n";
        if (texture != nullptr) texture->Release();
        if (resource != nullptr) resource->Release();
        srv->Release();
    }
    WriteRawFile(directory + L"\\texture_slots.txt", text.data(), text.size());
}

inline void CaptureSamplerSlots(ID3D11DeviceContext* context, const std::wstring& directory) {
    if (context == nullptr) return;
    ID3D11SamplerState* samplers[4] = {};
    context->PSGetSamplers(0, 4, samplers);
    std::string text;
    for (uint32_t slot = 0; slot < 4; ++slot) {
        ID3D11SamplerState* sampler = samplers[slot];
        if (sampler == nullptr) continue;
        D3D11_SAMPLER_DESC desc{};
        sampler->GetDesc(&desc);
        char line[256] = {};
        std::snprintf(
            line, sizeof(line),
            "slot=%u ok=1 filter=%u address_u=%u address_v=%u address_w=%u "
            "max_aniso=%u min_lod=%.3f max_lod=%.3f comparison=%u border=%u\n",
            slot, static_cast<unsigned>(desc.Filter),
            static_cast<unsigned>(desc.AddressU),
            static_cast<unsigned>(desc.AddressV),
            static_cast<unsigned>(desc.AddressW), desc.MaxAnisotropy,
            desc.MinLOD, desc.MaxLOD,
            static_cast<unsigned>(desc.ComparisonFunc),
            static_cast<unsigned>(desc.BorderColor[0]));
        text += line;
        sampler->Release();
    }
    WriteRawFile(directory + L"\\sampler_slots.txt", text.data(), text.size());
}

inline void CaptureConstantBuffers(ID3D11DeviceContext* context, FullDrawState* state) {
    for (UINT stage = 0; stage < 2; ++stage) {
        ID3D11Buffer* buffers[8] = {};
        if (stage == 0) {
            context->VSGetConstantBuffers(0, 8, buffers);
        } else {
            context->PSGetConstantBuffers(0, 8, buffers);
        }
        for (UINT slot = 0; slot < 8; ++slot) {
            if (buffers[slot] == nullptr) continue;
            wchar_t name[32] = {};
            std::swprintf(name, 32, L"\\%s_cb%u.bin", stage == 0 ? L"vs" : L"ps", slot);
            uint64_t bytes = 0;
            CaptureBuffer(context, buffers[slot], 0, state->directory + name, &bytes);
            if (stage == 0) {
                state->vs_cb_bytes[slot] = bytes;
            } else {
                state->ps_cb_bytes[slot] = bytes;
            }
            buffers[slot]->Release();
        }
    }
}

inline void WriteConstantBufferList(const FullDrawState& state) {
    std::string text;
    for (UINT stage = 0; stage < 2; ++stage) {
        for (UINT slot = 0; slot < 8; ++slot) {
            const uint64_t bytes =
                stage == 0 ? state.vs_cb_bytes[slot] : state.ps_cb_bytes[slot];
            if (bytes == 0) continue;
            char line[128] = {};
            std::snprintf(line, sizeof(line), "stage=%s slot=%u bytes=%llu file=%s_cb%u.bin\n",
                          stage == 0 ? "vs" : "ps", slot,
                          static_cast<unsigned long long>(bytes),
                          stage == 0 ? "vs" : "ps", slot);
            text += line;
        }
    }
    WriteRawFile(state.directory + L"\\constant_buffers.txt", text.data(), text.size());
}

inline bool ParseFullDrawRange(uint32_t* start, uint32_t* end) {
    wchar_t text[32] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_RANGE", text, 32);
    if (length == 0) return false;
    *start = 1;
    *end = 0;
    if (length >= 32) return true;
    wchar_t* cursor = text;
    wchar_t* stop = nullptr;
    const unsigned long first = wcstoul(cursor, &stop, 10);
    if (stop == cursor) return true;
    unsigned long last = first;
    if (*stop == L'-') {
        cursor = stop + 1;
        last = wcstoul(cursor, &stop, 10);
        if (stop == cursor) return true;
    }
    if (*stop != 0 || last < first) return true;
    *start = static_cast<uint32_t>(first);
    *end = static_cast<uint32_t>(last);
    return true;
}

inline void AppendFrameCaptureLine(uint32_t ordinal) {
    wchar_t base[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_DIR", base, MAX_PATH) == 0) {
        return;
    }
    const std::wstring path = std::wstring(base) + L"\\frame.txt";
    const std::string line = "draw=" + std::to_string(ordinal) + " dir=draw_" +
                             std::to_string(ordinal) + "\n";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written,
              nullptr);
    CloseHandle(file);
}

inline bool DrawOcclusionRequested() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_OCCLUSION", text, 8);
    return length > 0 && length < 8 && text[0] == L'1';
}

inline bool BeginFullDrawCapture(ID3D11DeviceContext* context, uint32_t ordinal, bool indexed,
                                 UINT count, UINT start, INT base_vertex,
                                 UINT instance_count = 1, UINT start_instance = 0,
                                 bool instanced = false,
                                 ID3D11Buffer* indirect_buffer = nullptr,
                                 UINT indirect_offset = 0) {
    wchar_t directory[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;
    const std::wstring frame_base = directory;
    // Optional frame-range capture: each draw in the range is written to its own
    // subdirectory and appended to frame.txt in draw order. The single-draw
    // VULTRA_DRAW_FULL_INDEX path is unchanged when the range is absent.
    uint32_t range_start = 0;
    uint32_t range_end = 0;
    const bool range_capture = ParseFullDrawRange(&range_start, &range_end);
    if (range_capture) {
        if (range_start > range_end || ordinal < range_start ||
            ordinal > range_end) {
            return false;
        }
        if (range_end - range_start + 1 > 512) {
            // Bound the disk cost of a single range capture.
            return false;
        }
        // The per-draw subdirectories are created below; the base directory
        // must exist first or every CreateDirectoryW would fail silently.
        EnsureDirectoryExists(directory);
        const std::wstring subdirectory =
            std::wstring(directory) + L"\\draw_" + std::to_wstring(ordinal);
        CreateDirectoryW(subdirectory.c_str(), nullptr);
        const size_t copied = subdirectory.copy(directory, MAX_PATH - 1);
        directory[copied] = 0;
    }
    if (context == nullptr || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return false;
    wchar_t target_text[16] = {};
    const DWORD target_length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_INDEX", target_text, 16);
    const auto parse_env_u32 = [](const wchar_t* text, uint32_t* out) {
        if (text == nullptr || *text == 0) return false;
        wchar_t* end = nullptr;
        const unsigned long long value = wcstoull(text, &end, 10);
        if (end == text || *end != 0 || value > 0xffffffffull) return false;
        *out = static_cast<uint32_t>(value);
        return true;
    };
    const auto parse_env_u64 = [](const wchar_t* text, uint64_t* out) {
        if (text == nullptr || *text == 0) return false;
        wchar_t* end = nullptr;
        const unsigned long long value = wcstoull(text, &end, 16);
        if (end == text || *end != 0) return false;
        *out = static_cast<uint64_t>(value);
        return true;
    };
    uint32_t target = 0;
    if (target_length > 0 &&
        (target_length >= 16 || !parse_env_u32(target_text, &target))) {
        return false;
    }
    // Research-only selectors for targeted captures. They are read from the
    // game process environment and never change the game's D3D state.
    wchar_t filter_text[16] = {};
    const DWORD stencil_length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_REQUIRE_STENCIL", filter_text, 16);
    bool require_stencil = false;
    if (stencil_length > 0) {
        uint32_t value = 0;
        if (stencil_length >= 16 || !parse_env_u32(filter_text, &value)) return false;
        require_stencil = value != 0;
    }
    const DWORD nontrivial_length = GetEnvironmentVariableW(
        L"VULTRA_DRAW_FULL_REQUIRE_STENCIL_NONTRIVIAL", filter_text, 16);
    bool require_nontrivial_stencil = false;
    if (nontrivial_length > 0) {
        uint32_t value = 0;
        if (nontrivial_length >= 16 || !parse_env_u32(filter_text, &value)) return false;
        require_nontrivial_stencil = value != 0;
    }
    const DWORD compare_length = GetEnvironmentVariableW(
        L"VULTRA_DRAW_FULL_REQUIRE_STENCIL_COMPARE", filter_text, 16);
    bool require_stencil_compare = false;
    if (compare_length > 0) {
        uint32_t value = 0;
        if (compare_length >= 16 || !parse_env_u32(filter_text, &value)) return false;
        require_stencil_compare = value != 0;
    }
    const DWORD targets_length = GetEnvironmentVariableW(
        L"VULTRA_DRAW_FULL_REQUIRE_CAPTURE_TARGETS", filter_text, 16);
    bool require_capture_targets = false;
    if (targets_length > 0) {
        uint32_t value = 0;
        if (targets_length >= 16 || !parse_env_u32(filter_text, &value)) return false;
        require_capture_targets = value != 0;
    }
    const DWORD vb_length = GetEnvironmentVariableW(
        L"VULTRA_DRAW_FULL_REQUIRE_VB", filter_text, 16);
    bool require_vertex_buffer = false;
    if (vb_length > 0) {
        uint32_t value = 0;
        if (vb_length >= 16 || !parse_env_u32(filter_text, &value)) return false;
        require_vertex_buffer = value != 0;
    }
    const DWORD mrt_length = GetEnvironmentVariableW(
        L"VULTRA_DRAW_FULL_MRT", filter_text, 16);
    uint32_t mrt_count = 0;
    if (mrt_length > 0) {
        uint32_t value = 0;
        if (mrt_length >= 16 || !parse_env_u32(filter_text, &value)) {
            return false;
        }
        if (value == 1) {
            mrt_count = 2;
        } else if (value >= 2 && value <= 4) {
            mrt_count = value;
        } else if (value != 0) {
            return false;
        }
    }
    const DWORD vs_cb_length = GetEnvironmentVariableW(
        L"VULTRA_DRAW_FULL_MIN_VS_CBS", filter_text, 16);
    uint32_t min_vs_cbs = 0;
    if (vs_cb_length > 0 &&
        (vs_cb_length >= 16 || !parse_env_u32(filter_text, &min_vs_cbs))) {
        return false;
    }
    const DWORD ps_cb_length = GetEnvironmentVariableW(
        L"VULTRA_DRAW_FULL_MIN_PS_CBS", filter_text, 16);
    uint32_t min_ps_cbs = 0;
    if (ps_cb_length > 0 &&
        (ps_cb_length >= 16 || !parse_env_u32(filter_text, &min_ps_cbs))) {
        return false;
    }
    const DWORD srv_length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_MIN_SRVS", filter_text, 16);
    uint32_t min_srvs = 0;
    if (srv_length > 0 &&
        (srv_length >= 16 || !parse_env_u32(filter_text, &min_srvs))) {
        return false;
    }
    wchar_t hash_text[32] = {};
    const DWORD vs_hash_length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_VS_HASH", hash_text, 32);
    bool require_vs_hash = false;
    uint64_t required_vs_hash = 0;
    if (vs_hash_length > 0) {
        if (vs_hash_length >= 32 || !parse_env_u64(hash_text, &required_vs_hash)) {
            return false;
        }
        require_vs_hash = true;
    }
    const DWORD ps_hash_length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_PS_HASH", hash_text, 32);
    bool require_ps_hash = false;
    uint64_t required_ps_hash = 0;
    if (ps_hash_length > 0) {
        if (ps_hash_length >= 32 || !parse_env_u64(hash_text, &required_ps_hash)) {
            return false;
        }
        require_ps_hash = true;
    }
    const bool filtered = require_stencil || require_nontrivial_stencil ||
                          require_stencil_compare || require_capture_targets ||
                          require_vertex_buffer || mrt_count > 0 ||
                          min_vs_cbs > 0 || min_ps_cbs > 0 || min_srvs > 0 ||
                          require_vs_hash || require_ps_hash || range_capture;
    if (!filtered && ordinal != target) return false;
    wchar_t trigger_path[MAX_PATH] = {};
    const DWORD trigger_length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_TRIGGER", trigger_path, MAX_PATH);
    if (trigger_length >= MAX_PATH) return false;
    if (trigger_length > 0 &&
        GetFileAttributesW(trigger_path) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    if (filtered) {
        if (require_stencil) {
            ID3D11DepthStencilState* depth_state = nullptr;
            UINT stencil_ref = 0;
            context->OMGetDepthStencilState(&depth_state, &stencil_ref);
            D3D11_DEPTH_STENCIL_DESC depth_desc{};
            if (depth_state != nullptr) {
                depth_state->GetDesc(&depth_desc);
                depth_state->Release();
            }
            if (!depth_desc.StencilEnable) return false;
        }
        if (mrt_count > 0) {
            ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
            ID3D11DepthStencilView* dsv = nullptr;
            context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views,
                                        &dsv);
            uint32_t bound_targets = 0;
            for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
                if (views[i] != nullptr) {
                    ++bound_targets;
                    views[i]->Release();
                }
            }
            if (dsv != nullptr) dsv->Release();
            // The synthetic replay captures slots 0..N-1; a different bound
            // count must not be silently truncated to this capture shape.
            if (bound_targets != mrt_count) return false;
        }
        if (require_nontrivial_stencil) {
            ID3D11DepthStencilState* depth_state = nullptr;
            UINT stencil_ref = 0;
            context->OMGetDepthStencilState(&depth_state, &stencil_ref);
            D3D11_DEPTH_STENCIL_DESC depth_desc{};
            if (depth_state != nullptr) {
                depth_state->GetDesc(&depth_desc);
                depth_state->Release();
            }
            if (!depth_desc.StencilEnable) return false;
            if (depth_desc.StencilReadMask == 0) return false;
            const auto keep = [](D3D11_STENCIL_OP op) {
                return op == D3D11_STENCIL_OP_KEEP;
            };
            const bool front_trivial =
                depth_desc.FrontFace.StencilFunc == D3D11_COMPARISON_ALWAYS &&
                keep(depth_desc.FrontFace.StencilPassOp) &&
                keep(depth_desc.FrontFace.StencilFailOp) &&
                keep(depth_desc.FrontFace.StencilDepthFailOp);
            const bool back_trivial =
                depth_desc.BackFace.StencilFunc == D3D11_COMPARISON_ALWAYS &&
                keep(depth_desc.BackFace.StencilPassOp) &&
                keep(depth_desc.BackFace.StencilFailOp) &&
                keep(depth_desc.BackFace.StencilDepthFailOp);
            if (front_trivial && back_trivial) return false;
        }
        if (require_stencil_compare) {
            ID3D11DepthStencilState* depth_state = nullptr;
            UINT stencil_ref = 0;
            context->OMGetDepthStencilState(&depth_state, &stencil_ref);
            D3D11_DEPTH_STENCIL_DESC depth_desc{};
            if (depth_state != nullptr) {
                depth_state->GetDesc(&depth_desc);
                depth_state->Release();
            }
            if (!depth_desc.StencilEnable || depth_desc.StencilReadMask == 0 ||
                (depth_desc.FrontFace.StencilFunc == D3D11_COMPARISON_ALWAYS &&
                 depth_desc.BackFace.StencilFunc == D3D11_COMPARISON_ALWAYS)) {
                return false;
            }
        }
        if (require_capture_targets) {
            ID3D11RenderTargetView* rtv = nullptr;
            ID3D11DepthStencilView* dsv = nullptr;
            context->OMGetRenderTargets(1, &rtv, &dsv);
            bool targets_ok = false;
            if (rtv != nullptr) {
                D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
                rtv->GetDesc(&rtv_desc);
                ID3D11Resource* resource = nullptr;
                rtv->GetResource(&resource);
                ID3D11Texture2D* texture = nullptr;
                if (resource != nullptr) {
                    resource->QueryInterface(IID_PPV_ARGS(&texture));
                }
                if (texture != nullptr) {
                    D3D11_TEXTURE2D_DESC desc{};
                    texture->GetDesc(&desc);
                    const DXGI_FORMAT format = rtv_desc.Format;
                    targets_ok =
                        rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D &&
                        rtv_desc.Texture2D.MipSlice == 0 &&
                        (format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                         format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                         format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                         format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) &&
                        desc.SampleDesc.Count == 1;
                    texture->Release();
                }
                if (resource != nullptr) resource->Release();
                rtv->Release();
            }
            if (targets_ok && dsv != nullptr) {
                D3D11_DEPTH_STENCIL_VIEW_DESC dsv_desc{};
                dsv->GetDesc(&dsv_desc);
                targets_ok =
                    dsv_desc.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D &&
                    dsv_desc.Texture2D.MipSlice == 0 &&
                    (dsv_desc.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ||
                     dsv_desc.Format == DXGI_FORMAT_D24_UNORM_S8_UINT);
            }
            if (dsv != nullptr) dsv->Release();
            if (!targets_ok) return false;
        }
        if (require_vertex_buffer) {
            ID3D11Buffer* vertex_buffer = nullptr;
            UINT stride = 0;
            UINT offset = 0;
            context->IAGetVertexBuffers(0, 1, &vertex_buffer, &stride, &offset);
            const bool ok = vertex_buffer != nullptr && stride > 0;
            if (vertex_buffer != nullptr) vertex_buffer->Release();
            if (!ok) return false;
        }
        if (min_vs_cbs > 0 || min_ps_cbs > 0) {
            ID3D11Buffer* vs_buffers[8] = {};
            ID3D11Buffer* ps_buffers[8] = {};
            context->VSGetConstantBuffers(0, 8, vs_buffers);
            context->PSGetConstantBuffers(0, 8, ps_buffers);
            uint32_t vs_count = 0;
            uint32_t ps_count = 0;
            for (auto* buffer : vs_buffers) {
                if (buffer != nullptr) {
                    ++vs_count;
                    buffer->Release();
                }
            }
            for (auto* buffer : ps_buffers) {
                if (buffer != nullptr) {
                    ++ps_count;
                    buffer->Release();
                }
            }
            if (vs_count < min_vs_cbs || ps_count < min_ps_cbs) return false;
        }
        if (min_srvs > 0) {
            ID3D11ShaderResourceView* srvs[4] = {};
            context->PSGetShaderResources(0, 4, srvs);
            uint32_t srv_count = 0;
            for (auto* srv : srvs) {
                if (srv != nullptr) ++srv_count;
            }
            for (auto* srv : srvs) {
                if (srv != nullptr) srv->Release();
            }
            if (srv_count < min_srvs) return false;
        }
        if (require_vs_hash || require_ps_hash) {
            ID3D11VertexShader* vs = nullptr;
            ID3D11PixelShader* ps = nullptr;
            context->VSGetShader(&vs, nullptr, nullptr);
            context->PSGetShader(&ps, nullptr, nullptr);
            const uint64_t vs_hash = LookupShaderHash(vs, true);
            const uint64_t ps_hash = LookupShaderHash(ps, false);
            if (vs != nullptr) vs->Release();
            if (ps != nullptr) ps->Release();
            if (require_vs_hash && vs_hash != required_vs_hash) return false;
            if (require_ps_hash && ps_hash != required_ps_hash) return false;
        }
        if (!range_capture) {
            wchar_t skip_text[16] = {};
            const DWORD skip_length =
                GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_MATCH_SKIP", skip_text, 16);
            uint32_t skip = 0;
            if (skip_length > 0 &&
                (skip_length >= 16 || !parse_env_u32(skip_text, &skip))) {
                return false;
            }
            static std::atomic<uint32_t> matched{0};
            const uint32_t match_index = matched.fetch_add(1);
            if (match_index != skip) return false;
        }
    }
    wchar_t min_instances_text[16] = {};
    const DWORD min_instances_length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_MIN_INSTANCES",
                                min_instances_text, 16);
    if (min_instances_length >= 16) return false;
    unsigned long minimum_instances = 0;
    if (min_instances_length > 0) {
        wchar_t* end = nullptr;
        minimum_instances = wcstoul(min_instances_text, &end, 10);
        if (end == min_instances_text || *end != 0) return false;
        if (indirect_buffer == nullptr && instanced &&
            instance_count < minimum_instances) {
            return false;
        }
    }
    static std::atomic<bool> captured{false};
    // The single-draw path is one-shot per process. The frame-range path needs
    // one capture per ordinal; the per-draw subdirectory keeps them separate.
    if (!range_capture && captured.exchange(true)) return false;
    if (range_capture) {
        static std::atomic<bool> frame_started{false};
        if (!frame_started.exchange(true)) {
            const std::string header =
                "range=" + std::to_string(range_start) + "-" +
                std::to_string(range_end) + "\n";
            WriteRawFile(frame_base + L"\\frame.txt", header.data(),
                         header.size());
        }
    }
    if (!CreateDirectoryW(directory, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        captured.store(false);
        return false;
    }
    g_full_draw = {};
    g_full_draw.directory = directory;
    g_full_draw.ordinal = ordinal;
    g_full_draw.indexed = indexed;
    g_full_draw.index_count = indexed ? count : 0;
    g_full_draw.start_index = indexed ? start : 0;
    g_full_draw.base_vertex = indexed ? base_vertex : 0;
    g_full_draw.vertex_count = indexed ? 0 : count;
    g_full_draw.start_vertex = indexed ? 0 : start;
    g_full_draw.instance_count = instance_count;
    g_full_draw.start_instance = start_instance;
    g_full_draw.instanced = instanced;
    {
        ID3D11Predicate* predicate = nullptr;
        BOOL predicate_value = TRUE;
        context->GetPredication(&predicate, &predicate_value);
        g_full_draw.predication = predicate != nullptr ? 1 : 0;
        g_full_draw.predication_value = predicate_value ? 1 : 0;
        if (predicate != nullptr) predicate->Release();
    }
    std::vector<uint8_t> captured_args;
    if (indirect_buffer != nullptr) {
        const UINT args_size = indexed ? 20u : 16u;
        if (!ReadBufferBytes(context, indirect_buffer, indirect_offset,
                             args_size, &captured_args) ||
            captured_args.size() != args_size) {
            captured.store(false);
            return false;
        }
        g_full_draw.indirect = true;
        g_full_draw.indirect_bytes =
            static_cast<uint32_t>(captured_args.size());
        g_full_draw.instanced = true;
        uint32_t values[5] = {};
        std::memcpy(values, captured_args.data(), captured_args.size());
        if (indexed) {
            g_full_draw.index_count = values[0];
            g_full_draw.instance_count = values[1];
            g_full_draw.start_index = values[2];
            g_full_draw.base_vertex = static_cast<INT>(values[3]);
            g_full_draw.start_instance = values[4];
        } else {
            g_full_draw.vertex_count = values[0];
            g_full_draw.instance_count = values[1];
            g_full_draw.start_vertex = values[2];
            g_full_draw.start_instance = values[3];
        }
        if (g_full_draw.instance_count == 0) {
            captured.store(false);
            return false;
        }
    }
    if (indirect_buffer != nullptr && instanced && minimum_instances > 0 &&
        g_full_draw.instance_count < minimum_instances) {
        captured.store(false);
        return false;
    }
    if (indirect_buffer != nullptr) {
        if (!WriteRawFile(std::wstring(directory) + L"\\indirect_args.bin",
                          captured_args.data(), captured_args.size())) {
            captured.store(false);
            return false;
        }
    }
    g_full_draw.active = true;

    ID3D11Buffer* vertex_buffers[16] = {};
    UINT vertex_strides[16] = {};
    UINT vertex_offsets[16] = {};
    context->IAGetVertexBuffers(0, 16, vertex_buffers, vertex_strides, vertex_offsets);
    for (UINT slot = 0; slot < 16; ++slot) {
        if (vertex_buffers[slot] == nullptr) continue;
        wchar_t name[32] = {};
        std::swprintf(name, 32, L"\\vb%u.bin", slot);
        uint64_t bytes = 0;
        CaptureBuffer(context, vertex_buffers[slot], vertex_offsets[slot],
                      g_full_draw.directory + name, &bytes);
        if (bytes > 0) {
            g_full_draw.vertex_buffers.push_back(
                {slot, vertex_strides[slot], vertex_offsets[slot], bytes});
            if (slot == 0) {
                g_full_draw.stride = vertex_strides[slot];
                g_full_draw.vb_offset = vertex_offsets[slot];
                g_full_draw.vb_bytes = bytes;
                CopyFileW((g_full_draw.directory + L"\\vb0.bin").c_str(),
                          (g_full_draw.directory + L"\\vb.bin").c_str(), TRUE);
            }
        }
        vertex_buffers[slot]->Release();
    }
    if (indexed) {
        ID3D11Buffer* index_buffer = nullptr;
        context->IAGetIndexBuffer(&index_buffer, &g_full_draw.ib_format,
                                  &g_full_draw.ib_offset);
        CaptureBuffer(context, index_buffer, g_full_draw.ib_offset,
                      g_full_draw.directory + L"\\ib.bin", &g_full_draw.ib_bytes);
        if (index_buffer != nullptr) index_buffer->Release();
    }

    ID3D11InputLayout* layout = nullptr;
    context->IAGetInputLayout(&layout);
    g_full_draw.input_elements = LookupInputLayout(layout);
    if (layout != nullptr) layout->Release();

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    context->VSGetShader(&vs, nullptr, nullptr);
    context->PSGetShader(&ps, nullptr, nullptr);
    g_full_draw.vs_hash = LookupShaderHash(vs, true);
    g_full_draw.ps_hash = LookupShaderHash(ps, false);
    if (vs != nullptr) vs->Release();
    if (ps != nullptr) ps->Release();
    CaptureConstantBuffers(context, &g_full_draw);

    ID3D11ShaderResourceView* srv = nullptr;
    context->PSGetShaderResources(0, 1, &srv);
    if (srv != nullptr) {
        CaptureTexture(context, srv, g_full_draw.directory + L"\\texture.bin", &g_full_draw);
        srv->Release();
    }
    CaptureTextureSlots(context, g_full_draw.directory);
    CaptureSamplerSlots(context, g_full_draw.directory);
    ID3D11SamplerState* sampler = nullptr;
    context->PSGetSamplers(0, 1, &sampler);
    if (sampler != nullptr) {
        D3D11_SAMPLER_DESC desc{};
        sampler->GetDesc(&desc);
        g_full_draw.sampler_ok = true;
        g_full_draw.sampler_filter = desc.Filter;
        g_full_draw.sampler_address_u = desc.AddressU;
        g_full_draw.sampler_address_v = desc.AddressV;
        g_full_draw.sampler_address_w = desc.AddressW;
        g_full_draw.sampler_max_anisotropy = desc.MaxAnisotropy;
        g_full_draw.sampler_min_lod = desc.MinLOD;
        g_full_draw.sampler_max_lod = desc.MaxLOD;
        sampler->Release();
    }

    UINT viewport_count = 1;
    context->RSGetViewports(&viewport_count, &g_full_draw.viewport);
    context->IAGetPrimitiveTopology(&g_full_draw.topology);
    ID3D11BlendState* blend = nullptr;
    FLOAT factor[4] = {};
    UINT sample_mask = 0xFFFFFFFFu;
    context->OMGetBlendState(&blend, factor, &sample_mask);
    g_full_draw.om_sample_mask = sample_mask;
    if (blend != nullptr) {
        D3D11_BLEND_DESC desc{};
        blend->GetDesc(&desc);
        g_full_draw.blend_enable = desc.RenderTarget[0].BlendEnable != FALSE;
        g_full_draw.blend_write_mask = desc.RenderTarget[0].RenderTargetWriteMask;
        g_full_draw.src_blend = desc.RenderTarget[0].SrcBlend;
        g_full_draw.dest_blend = desc.RenderTarget[0].DestBlend;
        g_full_draw.blend_op = desc.RenderTarget[0].BlendOp;
        g_full_draw.src_blend_alpha = desc.RenderTarget[0].SrcBlendAlpha;
        g_full_draw.dest_blend_alpha = desc.RenderTarget[0].DestBlendAlpha;
        g_full_draw.blend_op_alpha = desc.RenderTarget[0].BlendOpAlpha;
        for (int i = 0; i < 4; ++i) g_full_draw.blend_factor[i] = factor[i];
        const bool independent = desc.IndependentBlendEnable != FALSE;
        const auto& rt1 = independent ? desc.RenderTarget[1]
                                      : desc.RenderTarget[0];
        g_full_draw.independent_blend = independent;
        g_full_draw.blend1_enable = rt1.BlendEnable != FALSE;
        g_full_draw.blend1_write_mask = rt1.RenderTargetWriteMask;
        g_full_draw.src_blend1 = rt1.SrcBlend;
        g_full_draw.dest_blend1 = rt1.DestBlend;
        g_full_draw.blend_op1 = rt1.BlendOp;
        g_full_draw.src_blend_alpha1 = rt1.SrcBlendAlpha;
        g_full_draw.dest_blend_alpha1 = rt1.DestBlendAlpha;
        g_full_draw.blend_op_alpha1 = rt1.BlendOpAlpha;
        blend->Release();
    }
    ID3D11DepthStencilState* depth = nullptr;
    UINT stencil_ref = 0;
    context->OMGetDepthStencilState(&depth, &stencil_ref);
    if (depth != nullptr) {
        D3D11_DEPTH_STENCIL_DESC desc{};
        depth->GetDesc(&desc);
        g_full_draw.depth_enable = desc.DepthEnable != FALSE;
        g_full_draw.depth_write = desc.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
        g_full_draw.depth_func = desc.DepthFunc;
        g_full_draw.stencil_enable = desc.StencilEnable != FALSE;
        g_full_draw.stencil_read_mask = desc.StencilReadMask;
        g_full_draw.stencil_write_mask = desc.StencilWriteMask;
        g_full_draw.stencil_ref = stencil_ref;
        g_full_draw.front_stencil_func = desc.FrontFace.StencilFunc;
        g_full_draw.front_stencil_pass_op = desc.FrontFace.StencilPassOp;
        g_full_draw.front_stencil_fail_op = desc.FrontFace.StencilFailOp;
        g_full_draw.front_stencil_depth_fail_op = desc.FrontFace.StencilDepthFailOp;
        g_full_draw.back_stencil_func = desc.BackFace.StencilFunc;
        g_full_draw.back_stencil_pass_op = desc.BackFace.StencilPassOp;
        g_full_draw.back_stencil_fail_op = desc.BackFace.StencilFailOp;
        g_full_draw.back_stencil_depth_fail_op = desc.BackFace.StencilDepthFailOp;
        depth->Release();
    }
    ID3D11RasterizerState* raster = nullptr;
    context->RSGetState(&raster);
    if (raster != nullptr) {
        D3D11_RASTERIZER_DESC desc{};
        raster->GetDesc(&desc);
        g_full_draw.fill_mode = desc.FillMode;
        g_full_draw.cull_mode = desc.CullMode;
        g_full_draw.front_counter_clockwise = desc.FrontCounterClockwise != FALSE;
        g_full_draw.depth_bias = desc.DepthBias;
        g_full_draw.slope_scaled_depth_bias = desc.SlopeScaledDepthBias;
        g_full_draw.depth_bias_clamp = desc.DepthBiasClamp;
        g_full_draw.scissor_enable = desc.ScissorEnable != FALSE;
        raster->Release();
    }
    UINT scissor_count = 1;
    D3D11_RECT scissor_rect{};
    context->RSGetScissorRects(&scissor_count, &scissor_rect);
    if (scissor_count > 0) g_full_draw.scissor_rect = scissor_rect;

    CaptureRTVs(context, &g_full_draw, true);
    CaptureDepthStencil(context, g_full_draw.directory + L"\\depth_before.bin",
                        &g_full_draw, true);
    return true;
}

// Block until the GPU has finished the captured draw so the after readback
// cannot observe stale content.
inline void WaitForDrawCompletion(ID3D11DeviceContext* context) {
    if (context == nullptr) return;
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (device == nullptr) return;
    D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
    ID3D11Query* query = nullptr;
    if (SUCCEEDED(device->CreateQuery(&desc, &query)) && query != nullptr) {
        context->End(query);
        while (context->GetData(query, nullptr, 0, 0) == S_FALSE) {
        }
        query->Release();
    }
    device->Release();
}

inline void EndFullDrawCapture(ID3D11DeviceContext* context) {
    if (!g_full_draw.active) return;
    WaitForDrawCompletion(context);
    CaptureRTVs(context, &g_full_draw, false);
    CaptureDepthStencil(context, g_full_draw.directory + L"\\depth_after.bin",
                        &g_full_draw, false);
    char text[4096] = {};
    const CapturedRTVSlot slot1 =
        g_full_draw.rtv_slots.size() > 1 ? g_full_draw.rtv_slots[1]
                                         : CapturedRTVSlot{};
    const CapturedRTVSlot slot2 =
        g_full_draw.rtv_slots.size() > 2 ? g_full_draw.rtv_slots[2]
                                         : CapturedRTVSlot{};
    const CapturedRTVSlot slot3 =
        g_full_draw.rtv_slots.size() > 3 ? g_full_draw.rtv_slots[3]
                                         : CapturedRTVSlot{};
    char extra_slots[512] = {};
    size_t extra_length = 0;
    if (g_full_draw.rtv_slots.size() > 2) {
        extra_length += static_cast<size_t>(std::snprintf(
            extra_slots + extra_length, sizeof(extra_slots) - extra_length,
            "rtv2_format=%u rtv2_width=%u rtv2_height=%u rtv2_samples=%u "
            "rtv2_ok=%d ",
            static_cast<unsigned>(slot2.format), slot2.width, slot2.height,
            slot2.samples, slot2.ok ? 1 : 0));
    }
    if (g_full_draw.rtv_slots.size() > 3) {
        std::snprintf(
            extra_slots + extra_length, sizeof(extra_slots) - extra_length,
            "rtv3_format=%u rtv3_width=%u rtv3_height=%u rtv3_samples=%u "
            "rtv3_ok=%d ",
            static_cast<unsigned>(slot3.format), slot3.width, slot3.height,
            slot3.samples, slot3.ok ? 1 : 0);
    }
    std::snprintf(
        text, sizeof(text),
        "draw_index=%u type=%s index_count=%u start_index=%u base_vertex=%d vertex_count=%u "
        "start_vertex=%u instances=%u start_instance=%u predication=%u predication_value=%u occlusion=%llu indirect=%d indirect_bytes=%u stride=%u vb_offset=%u vb_bytes=%llu ib_format=%u ib_offset=%u "
        "ib_bytes=%llu input_elements=%u viewport=%.0f,%.0f,%.0fx%.0f topology=%u "
        "rtv_format=%u rtv_width=%u rtv_height=%u rtv_samples=%u rtv_layers=%u rtv_ok=%d "
        "rtv_id=%u rtv_resource_id=%u "
        "rtv_count=%u rtv1_format=%u rtv1_width=%u rtv1_height=%u rtv1_samples=%u rtv1_ok=%d %s"
        "blend=%d write_mask=%u src_blend=%u dest_blend=%u blend_op=%u "
        "src_blend_alpha=%u dest_blend_alpha=%u blend_op_alpha=%u "
        "independent_blend=%d blend1=%d write_mask1=%u src_blend1=%u "
        "dest_blend1=%u blend_op1=%u src_blend_alpha1=%u "
        "dest_blend_alpha1=%u blend_op_alpha1=%u "
        "blend_factor=%.3f,%.3f,%.3f,%.3f "
        "depth=%d depth_write=%d depth_func=%u dsv_ok=%d depth_format=%u depth_width=%u "
        "depth_height=%u depth_samples=%u depth_read_only=%d depth_mip_slice=%u stencil=%d "
        "stencil_read=%u stencil_write=%u stencil_ref=%u stencil_read_only=%d sample_mask=%u "
        "front_func=%u front_pass=%u "
        "front_fail=%u front_zfail=%u back_func=%u back_pass=%u back_fail=%u back_zfail=%u "
        "fill=%u cull=%u front_ccw=%d depth_bias=%d slope_bias=%.6f bias_clamp=%.6f "
        "scissor=%d texture_ok=%d texture_format=%u "
        "texture_width=%u texture_height=%u texture_mips=%u texture_srv_most=%u "
        "texture_srv_mips=%u sampler_ok=%d sampler_filter=%u "
        "address_u=%u address_v=%u address_w=%u max_aniso=%u min_lod=%.3f max_lod=%.3f "
        "vs=0x%016llx ps=0x%016llx scissor_rect=%ld,%ld,%ld,%ld\n",
        g_full_draw.ordinal,
        g_full_draw.indirect
            ? (g_full_draw.indexed ? "DrawIndexedInstancedIndirect"
                                   : "DrawInstancedIndirect")
            : (g_full_draw.instanced
                   ? (g_full_draw.indexed ? "DrawIndexedInstanced"
                                          : "DrawInstanced")
                   : (g_full_draw.indexed ? "DrawIndexed" : "Draw")),
        g_full_draw.index_count, g_full_draw.start_index,
        g_full_draw.base_vertex, g_full_draw.vertex_count,
        g_full_draw.start_vertex, g_full_draw.instance_count,
        g_full_draw.start_instance, g_full_draw.predication,
        g_full_draw.predication_value,
        static_cast<unsigned long long>(g_full_draw.occlusion_samples),
        g_full_draw.indirect ? 1 : 0,
        g_full_draw.indirect_bytes, g_full_draw.stride,
        g_full_draw.vb_offset, static_cast<unsigned long long>(g_full_draw.vb_bytes),
        static_cast<unsigned>(g_full_draw.ib_format), g_full_draw.ib_offset,
        static_cast<unsigned long long>(g_full_draw.ib_bytes),
        static_cast<unsigned>(g_full_draw.input_elements.size()),
        g_full_draw.viewport.TopLeftX, g_full_draw.viewport.TopLeftY, g_full_draw.viewport.Width,
        g_full_draw.viewport.Height, static_cast<unsigned>(g_full_draw.topology),
        static_cast<unsigned>(g_full_draw.rtv_format),
        g_full_draw.rtv_width, g_full_draw.rtv_height, g_full_draw.rtv_samples,
        g_full_draw.rtv_layers, g_full_draw.rtv_ok ? 1 : 0, g_full_draw.rtv_id,
        g_full_draw.rtv_resource_id, g_full_draw.rtv_count,
        static_cast<unsigned>(slot1.format), slot1.width, slot1.height,
        slot1.samples, slot1.ok ? 1 : 0, extra_slots,
        g_full_draw.blend_enable ? 1 : 0, g_full_draw.blend_write_mask,
        static_cast<unsigned>(g_full_draw.src_blend),
        static_cast<unsigned>(g_full_draw.dest_blend),
        static_cast<unsigned>(g_full_draw.blend_op),
        static_cast<unsigned>(g_full_draw.src_blend_alpha),
        static_cast<unsigned>(g_full_draw.dest_blend_alpha),
        static_cast<unsigned>(g_full_draw.blend_op_alpha),
        g_full_draw.independent_blend ? 1 : 0,
        g_full_draw.blend1_enable ? 1 : 0, g_full_draw.blend1_write_mask,
        static_cast<unsigned>(g_full_draw.src_blend1),
        static_cast<unsigned>(g_full_draw.dest_blend1),
        static_cast<unsigned>(g_full_draw.blend_op1),
        static_cast<unsigned>(g_full_draw.src_blend_alpha1),
        static_cast<unsigned>(g_full_draw.dest_blend_alpha1),
        static_cast<unsigned>(g_full_draw.blend_op_alpha1),
        g_full_draw.blend_factor[0],
        g_full_draw.blend_factor[1], g_full_draw.blend_factor[2],
        g_full_draw.blend_factor[3],
        g_full_draw.depth_enable ? 1 : 0, g_full_draw.depth_write ? 1 : 0,
        static_cast<unsigned>(g_full_draw.depth_func), g_full_draw.dsv_ok ? 1 : 0,
        static_cast<unsigned>(g_full_draw.depth_format), g_full_draw.depth_width,
        g_full_draw.depth_height, g_full_draw.depth_samples,
        g_full_draw.depth_read_only ? 1 : 0, g_full_draw.depth_mip_slice,
        g_full_draw.stencil_enable ? 1 : 0, g_full_draw.stencil_read_mask,
        g_full_draw.stencil_write_mask, g_full_draw.stencil_ref,
        g_full_draw.stencil_read_only ? 1 : 0, g_full_draw.om_sample_mask,
        static_cast<unsigned>(g_full_draw.front_stencil_func),
        static_cast<unsigned>(g_full_draw.front_stencil_pass_op),
        static_cast<unsigned>(g_full_draw.front_stencil_fail_op),
        static_cast<unsigned>(g_full_draw.front_stencil_depth_fail_op),
        static_cast<unsigned>(g_full_draw.back_stencil_func),
        static_cast<unsigned>(g_full_draw.back_stencil_pass_op),
        static_cast<unsigned>(g_full_draw.back_stencil_fail_op),
        static_cast<unsigned>(g_full_draw.back_stencil_depth_fail_op),
        static_cast<unsigned>(g_full_draw.fill_mode),
        static_cast<unsigned>(g_full_draw.cull_mode),
        g_full_draw.front_counter_clockwise ? 1 : 0, g_full_draw.depth_bias,
        g_full_draw.slope_scaled_depth_bias, g_full_draw.depth_bias_clamp,
        g_full_draw.scissor_enable ? 1 : 0, g_full_draw.texture_ok ? 1 : 0,
        static_cast<unsigned>(g_full_draw.texture_format), g_full_draw.texture_width,
        g_full_draw.texture_height, g_full_draw.texture_mips,
        g_full_draw.texture_srv_most_detailed_mip, g_full_draw.texture_srv_mips,
        g_full_draw.sampler_ok ? 1 : 0,
        static_cast<unsigned>(g_full_draw.sampler_filter),
        static_cast<unsigned>(g_full_draw.sampler_address_u),
        static_cast<unsigned>(g_full_draw.sampler_address_v),
        static_cast<unsigned>(g_full_draw.sampler_address_w),
        g_full_draw.sampler_max_anisotropy, g_full_draw.sampler_min_lod,
        g_full_draw.sampler_max_lod, static_cast<unsigned long long>(g_full_draw.vs_hash),
        static_cast<unsigned long long>(g_full_draw.ps_hash),
        static_cast<long>(g_full_draw.scissor_rect.left),
        static_cast<long>(g_full_draw.scissor_rect.top),
        static_cast<long>(g_full_draw.scissor_rect.right),
        static_cast<long>(g_full_draw.scissor_rect.bottom));
    WriteRawFile(g_full_draw.directory + L"\\manifest.txt", text, std::strlen(text));
    std::string layout_text;
    for (size_t i = 0; i < g_full_draw.input_elements.size(); ++i) {
        const auto& element = g_full_draw.input_elements[i];
        char line[256] = {};
        std::snprintf(line, sizeof(line),
                      "semantic=%s semantic_index=%u format=%u slot=%u offset=%u "
                      "classification=%u step=%u\n",
                      element.semantic, element.semantic_index,
                      static_cast<unsigned>(element.format), element.slot, element.offset,
                      static_cast<unsigned>(element.classification), element.instance_step);
        layout_text += line;
    }
    WriteRawFile(g_full_draw.directory + L"\\input_layout.txt", layout_text.data(),
                 layout_text.size());
    std::string vb_slots_text;
    for (const auto& buffer : g_full_draw.vertex_buffers) {
        char line[128] = {};
        std::snprintf(line, sizeof(line),
                      "slot=%u stride=%u offset=%u bytes=%llu file=vb%u.bin\n",
                      buffer.slot, buffer.stride, buffer.offset,
                      static_cast<unsigned long long>(buffer.bytes), buffer.slot);
        vb_slots_text += line;
    }
    WriteRawFile(g_full_draw.directory + L"\\vb_slots.txt", vb_slots_text.data(),
                 vb_slots_text.size());
    WriteConstantBufferList(g_full_draw);
    uint32_t range_start = 0;
    uint32_t range_end = 0;
    if (ParseFullDrawRange(&range_start, &range_end) &&
        range_start <= range_end) {
        AppendFrameCaptureLine(g_full_draw.ordinal);
    }
    g_full_draw.active = false;
}

inline uint32_t TextureRowBytes(DXGI_FORMAT format, uint32_t width, uint32_t height,
                                uint32_t* rows) {
    if (rows != nullptr) *rows = height;
    switch (format) {
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC4_UNORM:
    case DXGI_FORMAT_BC4_SNORM:
        if (rows != nullptr) *rows = (height + 3) / 4;
        return ((width + 3) / 4) * 8;
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC5_UNORM:
    case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC6H_UF16:
    case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_UNORM:
    case DXGI_FORMAT_BC7_UNORM_SRGB:
        if (rows != nullptr) *rows = (height + 3) / 4;
        return ((width + 3) / 4) * 16;
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_UINT:
        return width;
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8_UINT:
        return width * 2;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_UINT:
        return width * 4;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
        return width * 8;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
        return width * 16;
    default:
        return 0;
    }
}

struct TextureReadback {
    ID3D11Texture2D* staging = nullptr;
    ID3D11Texture2D* resolve = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t row_bytes = 0;
    uint32_t rows = 0;
    // Subresource that was requested; the staging texture holds the whole
    // resource, so the reader offsets by mip/slice.
    uint32_t mip = 0;
    uint32_t slice = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    bool ok = false;
};

inline void ReleaseTextureReadback(TextureReadback* readback) {
    if (readback == nullptr) return;
    if (readback->staging != nullptr) readback->staging->Release();
    if (readback->resolve != nullptr) readback->resolve->Release();
    *readback = {};
}

inline bool PrepareTextureReadback(ID3D11DeviceContext* context, ID3D11Texture2D* texture,
                                   DXGI_FORMAT format, TextureReadback* readback,
                                   uint32_t mip = 0, uint32_t slice = 0) {
    if (context == nullptr || texture == nullptr || readback == nullptr) return false;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    // The requested mip's extent, not the base level.
    const uint32_t mip_width = (std::max)(1u, desc.Width >> mip);
    const uint32_t mip_height = (std::max)(1u, desc.Height >> mip);
    uint32_t rows = 0;
    const uint32_t row_bytes = TextureRowBytes(format, mip_width, mip_height, &rows);
    if (row_bytes == 0 || desc.Width > 8192 || desc.Height > 8192) return false;
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (device == nullptr) return false;
    TextureReadback result;
    result.width = mip_width;
    result.height = mip_height;
    result.row_bytes = row_bytes;
    result.rows = rows;
    result.mip = mip;
    result.slice = slice;
    result.format = format;
    bool ok = true;
    ID3D11Texture2D* source = texture;
    if (desc.SampleDesc.Count > 1) {
        D3D11_TEXTURE2D_DESC resolve_desc = desc;
        resolve_desc.Format = format;
        resolve_desc.Usage = D3D11_USAGE_DEFAULT;
        resolve_desc.BindFlags = 0;
        resolve_desc.CPUAccessFlags = 0;
        resolve_desc.MiscFlags = 0;
        resolve_desc.SampleDesc.Count = 1;
        resolve_desc.SampleDesc.Quality = 0;
        ok = SUCCEEDED(device->CreateTexture2D(&resolve_desc, nullptr, &result.resolve)) &&
             result.resolve != nullptr;
        if (ok) {
            // Resolve the RTV's actual subresource, not always mip 0 slice 0.
            const UINT subresource = mip + slice * desc.MipLevels;
            context->ResolveSubresource(result.resolve, 0, texture, subresource,
                                        format);
            source = result.resolve;
        }
    }
    if (ok) {
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.MiscFlags = 0;
        staging_desc.SampleDesc.Count = 1;
        staging_desc.SampleDesc.Quality = 0;
        if (desc.SampleDesc.Count > 1) staging_desc.Format = format;
        ok = SUCCEEDED(device->CreateTexture2D(&staging_desc, nullptr, &result.staging)) &&
             result.staging != nullptr;
        if (ok) {
            context->CopyResource(result.staging, source);
            result.ok = true;
        }
    }
    device->Release();
    if (!ok) {
        ReleaseTextureReadback(&result);
        return false;
    }
    *readback = result;
    return true;
}

inline bool ReadTextureReadback(ID3D11DeviceContext* context, TextureReadback* readback,
                                const std::wstring& path) {
    if (context == nullptr || readback == nullptr || readback->staging == nullptr ||
        !readback->ok) {
        return false;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(readback->staging, readback->mip, D3D11_MAP_READ, 0,
                            &mapped))) {
        return false;
    }
    std::vector<uint8_t> pixels(static_cast<size_t>(readback->row_bytes) * readback->rows);
    const auto* slice_data = static_cast<const uint8_t*>(mapped.pData) +
                             static_cast<size_t>(readback->slice) * mapped.DepthPitch;
    for (uint32_t y = 0; y < readback->rows; ++y) {
        const auto* row = slice_data +
                          static_cast<size_t>(y) * mapped.RowPitch;
        std::memcpy(pixels.data() + static_cast<size_t>(y) * readback->row_bytes, row,
                    readback->row_bytes);
    }
    context->Unmap(readback->staging, 0);
    return WriteRawFile(path, pixels.data(), pixels.size());
}

inline ID3D11Buffer* PrepareBufferReadback(ID3D11DeviceContext* context,
                                           ID3D11Buffer* buffer) {
    if (context == nullptr || buffer == nullptr) return nullptr;
    D3D11_BUFFER_DESC desc{};
    buffer->GetDesc(&desc);
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (device == nullptr) return nullptr;
    D3D11_BUFFER_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;
    ID3D11Buffer* staging = nullptr;
    const HRESULT hr = device->CreateBuffer(&staging_desc, nullptr, &staging);
    device->Release();
    if (FAILED(hr) || staging == nullptr) return nullptr;
    context->CopyResource(staging, buffer);
    return staging;
}

inline bool ReadBufferReadback(ID3D11DeviceContext* context, ID3D11Buffer* staging,
                               uint64_t offset, uint64_t bytes, const std::wstring& path) {
    if (context == nullptr || staging == nullptr) return false;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) return false;
    const bool ok = WriteRawFile(
        path, static_cast<const uint8_t*>(mapped.pData) + offset, static_cast<size_t>(bytes));
    context->Unmap(staging, 0);
    return ok;
}

inline void WriteFullDrawManifest(const FullDrawState& state) {
    char text[2048] = {};
    std::snprintf(
        text, sizeof(text),
        "draw_index=%u type=%s index_count=%u start_index=%u base_vertex=%d vertex_count=%u "
        "start_vertex=%u instances=%u start_instance=%u indirect=%d indirect_bytes=%u stride=%u vb_offset=%u vb_bytes=%llu ib_format=%u ib_offset=%u "
        "ib_bytes=%llu input_elements=%u viewport=%.0f,%.0f,%.0fx%.0f topology=%u "
        "rtv_format=%u rtv_width=%u rtv_height=%u rtv_ok=%d blend=%d write_mask=%u "
        "src_blend=%u dest_blend=%u blend_op=%u src_blend_alpha=%u dest_blend_alpha=%u "
        "blend_op_alpha=%u independent_blend=%d blend1=%d write_mask1=%u "
        "src_blend1=%u dest_blend1=%u blend_op1=%u src_blend_alpha1=%u "
        "dest_blend_alpha1=%u blend_op_alpha1=%u sample_mask=%u "
        "blend_factor=%.3f,%.3f,%.3f,%.3f "
        "depth=%d depth_write=%d depth_func=%u dsv_ok=%d depth_format=%u depth_width=%u "
        "depth_height=%u depth_samples=%u depth_read_only=%d depth_mip_slice=%u stencil=%d "
        "stencil_read=%u stencil_write=%u stencil_ref=%u front_func=%u front_pass=%u "
        "front_fail=%u front_zfail=%u back_func=%u back_pass=%u back_fail=%u back_zfail=%u "
        "fill=%u cull=%u front_ccw=%d depth_bias=%d slope_bias=%.6f bias_clamp=%.6f "
        "scissor=%d texture_ok=%d texture_format=%u "
        "texture_width=%u texture_height=%u texture_mips=%u texture_srv_most=%u "
        "texture_srv_mips=%u sampler_ok=%d sampler_filter=%u "
        "address_u=%u address_v=%u address_w=%u max_aniso=%u min_lod=%.3f max_lod=%.3f "
        "vs=0x%016llx ps=0x%016llx scissor_rect=%ld,%ld,%ld,%ld\n",
        state.ordinal,
        state.indirect
            ? (state.indexed ? "DrawIndexedInstancedIndirect"
                             : "DrawInstancedIndirect")
            : (state.instanced
                   ? (state.indexed ? "DrawIndexedInstanced" : "DrawInstanced")
                   : (state.indexed ? "DrawIndexed" : "Draw")),
        state.index_count,
        state.start_index, state.base_vertex, state.vertex_count,
        state.start_vertex, state.instance_count, state.start_instance,
        state.indirect ? 1 : 0, state.indirect_bytes, state.stride,
        state.vb_offset,
        static_cast<unsigned long long>(state.vb_bytes),
        static_cast<unsigned>(state.ib_format), state.ib_offset,
        static_cast<unsigned long long>(state.ib_bytes),
        static_cast<unsigned>(state.input_elements.size()), state.viewport.TopLeftX,
        state.viewport.TopLeftY, state.viewport.Width, state.viewport.Height,
        static_cast<unsigned>(state.topology),
        static_cast<unsigned>(state.rtv_format), state.rtv_width, state.rtv_height,
        state.rtv_ok ? 1 : 0, state.blend_enable ? 1 : 0, state.blend_write_mask,
        static_cast<unsigned>(state.src_blend), static_cast<unsigned>(state.dest_blend),
        static_cast<unsigned>(state.blend_op),
        static_cast<unsigned>(state.src_blend_alpha),
        static_cast<unsigned>(state.dest_blend_alpha),
        static_cast<unsigned>(state.blend_op_alpha),
        state.independent_blend ? 1 : 0, state.blend1_enable ? 1 : 0,
        state.blend1_write_mask, static_cast<unsigned>(state.src_blend1),
        static_cast<unsigned>(state.dest_blend1),
        static_cast<unsigned>(state.blend_op1),
        static_cast<unsigned>(state.src_blend_alpha1),
        static_cast<unsigned>(state.dest_blend_alpha1),
        static_cast<unsigned>(state.blend_op_alpha1), state.om_sample_mask,
        state.blend_factor[0], state.blend_factor[1], state.blend_factor[2],
        state.blend_factor[3],
        state.depth_enable ? 1 : 0, state.depth_write ? 1 : 0,
        static_cast<unsigned>(state.depth_func), state.dsv_ok ? 1 : 0,
        static_cast<unsigned>(state.depth_format), state.depth_width, state.depth_height,
        state.depth_samples, state.depth_read_only ? 1 : 0, state.depth_mip_slice,
        state.stencil_enable ? 1 : 0, state.stencil_read_mask, state.stencil_write_mask,
        state.stencil_ref, static_cast<unsigned>(state.front_stencil_func),
        static_cast<unsigned>(state.front_stencil_pass_op),
        static_cast<unsigned>(state.front_stencil_fail_op),
        static_cast<unsigned>(state.front_stencil_depth_fail_op),
        static_cast<unsigned>(state.back_stencil_func),
        static_cast<unsigned>(state.back_stencil_pass_op),
        static_cast<unsigned>(state.back_stencil_fail_op),
        static_cast<unsigned>(state.back_stencil_depth_fail_op),
        static_cast<unsigned>(state.fill_mode),
        static_cast<unsigned>(state.cull_mode),
        state.front_counter_clockwise ? 1 : 0, state.depth_bias,
        state.slope_scaled_depth_bias, state.depth_bias_clamp,
        state.scissor_enable ? 1 : 0, state.texture_ok ? 1 : 0,
        static_cast<unsigned>(state.texture_format), state.texture_width, state.texture_height,
        state.texture_mips, state.texture_srv_most_detailed_mip, state.texture_srv_mips,
        state.sampler_ok ? 1 : 0,
        static_cast<unsigned>(state.sampler_filter),
        static_cast<unsigned>(state.sampler_address_u),
        static_cast<unsigned>(state.sampler_address_v),
        static_cast<unsigned>(state.sampler_address_w), state.sampler_max_anisotropy,
        state.sampler_min_lod, state.sampler_max_lod,
        static_cast<unsigned long long>(state.vs_hash),
        static_cast<unsigned long long>(state.ps_hash),
        static_cast<long>(state.scissor_rect.left),
        static_cast<long>(state.scissor_rect.top),
        static_cast<long>(state.scissor_rect.right),
        static_cast<long>(state.scissor_rect.bottom));
    WriteRawFile(state.directory + L"\\manifest.txt", text, std::strlen(text));
    std::string layout_text;
    for (const auto& element : state.input_elements) {
        char line[256] = {};
        std::snprintf(line, sizeof(line),
                      "semantic=%s semantic_index=%u format=%u slot=%u offset=%u "
                      "classification=%u step=%u\n",
                      element.semantic, element.semantic_index,
                      static_cast<unsigned>(element.format), element.slot, element.offset,
                      static_cast<unsigned>(element.classification), element.instance_step);
        layout_text += line;
    }
    WriteRawFile(state.directory + L"\\input_layout.txt", layout_text.data(),
                 layout_text.size());
    WriteConstantBufferList(state);
}

struct DeferredBufferReadback {
    ID3D11Buffer* staging = nullptr;
    uint64_t bytes = 0;
    uint32_t stage = 0;
    uint32_t slot = 0;
    std::wstring file_name;
};

// Deferred-context capture uses one diagnostic slot at a time. Resource copies
// are recorded into the game's command list and read back only after
// ExecuteCommandList on an immediate context has completed, because Map on a
// deferred context would observe unexecuted data.
struct DeferredDrawCapture {
    bool active = false;
    bool finished_recording = false;
    std::wstring directory;
    FullDrawState state;
    // Holds a reference for the capture lifetime so an app-released context
    // cannot be destroyed and have its address reused by another context.
    ID3D11DeviceContext* recorder = nullptr;
    ID3D11CommandList* command_list = nullptr;
    ID3D11Buffer* vb_staging = nullptr;
    ID3D11Buffer* ib_staging = nullptr;
    uint64_t vb_bytes = 0;
    uint64_t ib_bytes = 0;
    std::vector<DeferredBufferReadback> constant_buffers;
    TextureReadback texture;
    TextureReadback before;
    TextureReadback after;
};

inline std::mutex& DeferredCaptureMutex() {
    static std::mutex mutex;
    return mutex;
}

inline DeferredDrawCapture& DeferredCaptureState() {
    static DeferredDrawCapture capture;
    return capture;
}

inline std::atomic<bool>& DeferredCaptureClaimed() {
    static std::atomic<bool> claimed{false};
    return claimed;
}

inline void ReleaseDeferredCapture(DeferredDrawCapture* capture) {
    if (capture->vb_staging != nullptr) capture->vb_staging->Release();
    if (capture->ib_staging != nullptr) capture->ib_staging->Release();
    for (auto& constant_buffer : capture->constant_buffers) {
        if (constant_buffer.staging != nullptr) constant_buffer.staging->Release();
    }
    if (capture->command_list != nullptr) capture->command_list->Release();
    if (capture->recorder != nullptr) capture->recorder->Release();
    ReleaseTextureReadback(&capture->texture);
    ReleaseTextureReadback(&capture->before);
    ReleaseTextureReadback(&capture->after);
    *capture = {};
}

inline void RemoveDeferredCaptureFiles(const std::wstring& directory) {
    const wchar_t* const fixed_names[] = {
        L"manifest.txt", L"deferred_status.txt", L"vb.bin", L"ib.bin",
        L"texture.bin", L"rtv_before.bin", L"rtv_after.bin",
        L"constant_buffers.txt", L"input_layout.txt"};
    for (const wchar_t* name : fixed_names) {
        DeleteFileW((directory + L"\\" + name).c_str());
    }
    for (UINT stage = 0; stage < 2; ++stage) {
        for (UINT slot = 0; slot < 8; ++slot) {
            wchar_t name[32] = {};
            std::swprintf(name, 32, L"\\%s_cb%u.bin",
                          stage == 0 ? L"vs" : L"ps", slot);
            DeleteFileW((directory + name).c_str());
        }
    }
}

inline void PrepareDeferredConstantBuffers(ID3D11DeviceContext* context,
                                           DeferredDrawCapture* capture) {
    for (UINT stage = 0; stage < 2; ++stage) {
        ID3D11Buffer* buffers[8] = {};
        if (stage == 0) {
            context->VSGetConstantBuffers(0, 8, buffers);
        } else {
            context->PSGetConstantBuffers(0, 8, buffers);
        }
        for (UINT slot = 0; slot < 8; ++slot) {
            ID3D11Buffer* buffer = buffers[slot];
            if (buffer == nullptr) continue;
            D3D11_BUFFER_DESC desc{};
            buffer->GetDesc(&desc);
            ID3D11Buffer* staging = PrepareBufferReadback(context, buffer);
            if (staging != nullptr) {
                DeferredBufferReadback entry;
                entry.staging = staging;
                entry.bytes = desc.ByteWidth;
                entry.stage = stage;
                entry.slot = slot;
                wchar_t name[32] = {};
                std::swprintf(name, 32, L"%s_cb%u.bin",
                              stage == 0 ? L"vs" : L"ps", slot);
                entry.file_name = name;
                capture->constant_buffers.push_back(std::move(entry));
                if (stage == 0) {
                    capture->state.vs_cb_bytes[slot] = desc.ByteWidth;
                } else {
                    capture->state.ps_cb_bytes[slot] = desc.ByteWidth;
                }
            }
            buffer->Release();
        }
    }
}

inline bool DeferredCaptureCandidate(ID3D11DeviceContext* context) {
    ID3D11RenderTargetView* rtv = nullptr;
    context->OMGetRenderTargets(1, &rtv, nullptr);
    if (rtv == nullptr) return false;
    D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
    rtv->GetDesc(&rtv_desc);
    ID3D11Resource* resource = nullptr;
    rtv->GetResource(&resource);
    ID3D11Texture2D* texture = nullptr;
    if (resource != nullptr) resource->QueryInterface(IID_PPV_ARGS(&texture));
    bool ok = texture != nullptr;
    if (ok) {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        uint32_t rows = 0;
        // The deferred readback copies the whole resource. Reject views that
        // would make the manifest describe a different subresource.
        ok = rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D &&
             rtv_desc.Texture2D.MipSlice == 0 && desc.ArraySize == 1 &&
             TextureRowBytes(rtv_desc.Format, desc.Width, desc.Height, &rows) != 0;
    }
    if (texture != nullptr) texture->Release();
    if (resource != nullptr) resource->Release();
    rtv->Release();
    if (!ok) return false;
    ID3D11ShaderResourceView* srv = nullptr;
    context->PSGetShaderResources(0, 1, &srv);
    if (srv == nullptr) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv->GetDesc(&srv_desc);
    ok = srv_desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D;
    if (ok) {
        ID3D11Resource* srv_resource = nullptr;
        srv->GetResource(&srv_resource);
        ID3D11Texture2D* srv_texture = nullptr;
        if (srv_resource != nullptr) {
            srv_resource->QueryInterface(IID_PPV_ARGS(&srv_texture));
        }
        if (srv_texture != nullptr) {
            D3D11_TEXTURE2D_DESC desc{};
            srv_texture->GetDesc(&desc);
            uint32_t rows = 0;
            ok = srv_desc.Texture2D.MostDetailedMip == 0 &&
                 srv_desc.Texture2D.MipLevels == 1 && desc.ArraySize == 1 &&
                 TextureRowBytes(srv_desc.Format, desc.Width, desc.Height, &rows) != 0;
            srv_texture->Release();
        } else {
            ok = false;
        }
        if (srv_resource != nullptr) srv_resource->Release();
    }
    srv->Release();
    if (!ok) return false;
    ID3D11DepthStencilState* depth = nullptr;
    UINT stencil = 0;
    context->OMGetDepthStencilState(&depth, &stencil);
    bool depth_enabled = false;
    if (depth != nullptr) {
        D3D11_DEPTH_STENCIL_DESC desc{};
        depth->GetDesc(&desc);
        depth_enabled = desc.DepthEnable != FALSE;
        depth->Release();
    }
    return !depth_enabled;
}

inline bool BeginDeferredDrawCapture(ID3D11DeviceContext* context, uint32_t ordinal, bool indexed,
                                     UINT count, UINT start, INT base_vertex) {
    wchar_t directory[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;
    wchar_t enabled[8] = {};
    const DWORD enabled_length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_DEFERRED", enabled, 8);
    if (enabled_length == 0 || enabled_length >= 8 || enabled[0] == L'0') return false;
    if (context == nullptr || context->GetType() != D3D11_DEVICE_CONTEXT_DEFERRED) return false;
    if (DeferredCaptureClaimed().exchange(true)) return false;
    if (!DeferredCaptureCandidate(context)) {
        DeferredCaptureClaimed().store(false);
        return false;
    }
    if (!CreateDirectoryW(directory, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        DeferredCaptureClaimed().store(false);
        return false;
    }
    std::lock_guard<std::mutex> lock(DeferredCaptureMutex());
    DeferredDrawCapture& capture = DeferredCaptureState();
    if (capture.active) return false;
    RemoveDeferredCaptureFiles(directory);
    capture = {};
    capture.active = true;
    capture.directory = directory;
    capture.recorder = context;
    capture.state.directory = directory;
    capture.state.ordinal = ordinal;
    capture.state.indexed = indexed;
    context->AddRef();
    capture.state.index_count = indexed ? count : 0;
    capture.state.start_index = indexed ? start : 0;
    capture.state.base_vertex = indexed ? base_vertex : 0;
    capture.state.vertex_count = indexed ? 0 : count;
    capture.state.start_vertex = indexed ? 0 : start;

    ID3D11Buffer* vertex_buffer = nullptr;
    context->IAGetVertexBuffers(0, 1, &vertex_buffer, &capture.state.stride,
                                &capture.state.vb_offset);
    if (vertex_buffer != nullptr) {
        D3D11_BUFFER_DESC desc{};
        vertex_buffer->GetDesc(&desc);
        if (desc.ByteWidth > capture.state.vb_offset) {
            capture.vb_staging = PrepareBufferReadback(context, vertex_buffer);
            capture.vb_bytes = desc.ByteWidth - capture.state.vb_offset;
            capture.state.vb_bytes = capture.vb_bytes;
        }
        vertex_buffer->Release();
    }
    if (indexed) {
        ID3D11Buffer* index_buffer = nullptr;
        context->IAGetIndexBuffer(&index_buffer, &capture.state.ib_format,
                                  &capture.state.ib_offset);
        if (index_buffer != nullptr) {
            D3D11_BUFFER_DESC desc{};
            index_buffer->GetDesc(&desc);
            if (desc.ByteWidth > capture.state.ib_offset) {
                capture.ib_staging = PrepareBufferReadback(context, index_buffer);
                capture.ib_bytes = desc.ByteWidth - capture.state.ib_offset;
                capture.state.ib_bytes = capture.ib_bytes;
            }
            index_buffer->Release();
        }
    }

    ID3D11InputLayout* layout = nullptr;
    context->IAGetInputLayout(&layout);
    capture.state.input_elements = LookupInputLayout(layout);
    if (layout != nullptr) layout->Release();

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    context->VSGetShader(&vs, nullptr, nullptr);
    context->PSGetShader(&ps, nullptr, nullptr);
    capture.state.vs_hash = LookupShaderHash(vs, true);
    capture.state.ps_hash = LookupShaderHash(ps, false);
    if (vs != nullptr) vs->Release();
    if (ps != nullptr) ps->Release();
    PrepareDeferredConstantBuffers(context, &capture);

    ID3D11ShaderResourceView* srv = nullptr;
    context->PSGetShaderResources(0, 1, &srv);
    if (srv != nullptr) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv->GetDesc(&srv_desc);
        ID3D11Resource* resource = nullptr;
        srv->GetResource(&resource);
        ID3D11Texture2D* texture = nullptr;
        if (resource != nullptr) resource->QueryInterface(IID_PPV_ARGS(&texture));
        if (texture != nullptr) {
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            if (PrepareTextureReadback(context, texture, srv_desc.Format, &capture.texture)) {
                capture.state.texture_ok = true;
                capture.state.texture_width = desc.Width;
                capture.state.texture_height = desc.Height;
                capture.state.texture_format = srv_desc.Format;
                capture.state.texture_mips = desc.MipLevels;
                if (srv_desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) {
                    capture.state.texture_srv_most_detailed_mip =
                        srv_desc.Texture2D.MostDetailedMip;
                    capture.state.texture_srv_mips = srv_desc.Texture2D.MipLevels;
                }
            }
            texture->Release();
        }
        if (resource != nullptr) resource->Release();
        srv->Release();
    }
    ID3D11SamplerState* sampler = nullptr;
    context->PSGetSamplers(0, 1, &sampler);
    if (sampler != nullptr) {
        D3D11_SAMPLER_DESC desc{};
        sampler->GetDesc(&desc);
        capture.state.sampler_ok = true;
        capture.state.sampler_filter = desc.Filter;
        capture.state.sampler_address_u = desc.AddressU;
        capture.state.sampler_address_v = desc.AddressV;
        capture.state.sampler_address_w = desc.AddressW;
        capture.state.sampler_max_anisotropy = desc.MaxAnisotropy;
        capture.state.sampler_min_lod = desc.MinLOD;
        capture.state.sampler_max_lod = desc.MaxLOD;
        sampler->Release();
    }

    UINT viewport_count = 1;
    context->RSGetViewports(&viewport_count, &capture.state.viewport);
    context->IAGetPrimitiveTopology(&capture.state.topology);
    UINT scissor_count = 1;
    D3D11_RECT scissor_rect{};
    context->RSGetScissorRects(&scissor_count, &scissor_rect);
    if (scissor_count > 0) capture.state.scissor_rect = scissor_rect;
    ID3D11BlendState* blend = nullptr;
    FLOAT factor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    UINT sample_mask = 0xFFFFFFFFu;
    context->OMGetBlendState(&blend, factor, &sample_mask);
    capture.state.om_sample_mask = sample_mask;
    if (blend != nullptr) {
        D3D11_BLEND_DESC desc{};
        blend->GetDesc(&desc);
        capture.state.blend_enable = desc.RenderTarget[0].BlendEnable != FALSE;
        capture.state.blend_write_mask = desc.RenderTarget[0].RenderTargetWriteMask;
        capture.state.src_blend = desc.RenderTarget[0].SrcBlend;
        capture.state.dest_blend = desc.RenderTarget[0].DestBlend;
        capture.state.blend_op = desc.RenderTarget[0].BlendOp;
        capture.state.src_blend_alpha = desc.RenderTarget[0].SrcBlendAlpha;
        capture.state.dest_blend_alpha = desc.RenderTarget[0].DestBlendAlpha;
        capture.state.blend_op_alpha = desc.RenderTarget[0].BlendOpAlpha;
        for (int i = 0; i < 4; ++i) capture.state.blend_factor[i] = factor[i];
        const bool independent = desc.IndependentBlendEnable != FALSE;
        const auto& rt1 = desc.RenderTarget[independent ? 1 : 0];
        capture.state.independent_blend = independent;
        capture.state.blend1_enable = rt1.BlendEnable != FALSE;
        capture.state.blend1_write_mask = rt1.RenderTargetWriteMask;
        capture.state.src_blend1 = rt1.SrcBlend;
        capture.state.dest_blend1 = rt1.DestBlend;
        capture.state.blend_op1 = rt1.BlendOp;
        capture.state.src_blend_alpha1 = rt1.SrcBlendAlpha;
        capture.state.dest_blend_alpha1 = rt1.DestBlendAlpha;
        capture.state.blend_op_alpha1 = rt1.BlendOpAlpha;
        blend->Release();
    }
    ID3D11DepthStencilState* depth = nullptr;
    UINT stencil_ref = 0;
    context->OMGetDepthStencilState(&depth, &stencil_ref);
    if (depth != nullptr) {
        D3D11_DEPTH_STENCIL_DESC desc{};
        depth->GetDesc(&desc);
        capture.state.depth_enable = desc.DepthEnable != FALSE;
        capture.state.depth_write = desc.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
        capture.state.depth_func = desc.DepthFunc;
        capture.state.stencil_enable = desc.StencilEnable != FALSE;
        capture.state.stencil_read_mask = desc.StencilReadMask;
        capture.state.stencil_write_mask = desc.StencilWriteMask;
        capture.state.stencil_ref = stencil_ref;
        capture.state.front_stencil_func = desc.FrontFace.StencilFunc;
        capture.state.front_stencil_pass_op = desc.FrontFace.StencilPassOp;
        capture.state.front_stencil_fail_op = desc.FrontFace.StencilFailOp;
        capture.state.front_stencil_depth_fail_op = desc.FrontFace.StencilDepthFailOp;
        capture.state.back_stencil_func = desc.BackFace.StencilFunc;
        capture.state.back_stencil_pass_op = desc.BackFace.StencilPassOp;
        capture.state.back_stencil_fail_op = desc.BackFace.StencilFailOp;
        capture.state.back_stencil_depth_fail_op = desc.BackFace.StencilDepthFailOp;
        depth->Release();
    }
    ID3D11RasterizerState* raster = nullptr;
    context->RSGetState(&raster);
    if (raster != nullptr) {
        D3D11_RASTERIZER_DESC desc{};
        raster->GetDesc(&desc);
        capture.state.fill_mode = desc.FillMode;
        capture.state.cull_mode = desc.CullMode;
        capture.state.front_counter_clockwise = desc.FrontCounterClockwise != FALSE;
        capture.state.depth_bias = desc.DepthBias;
        capture.state.slope_scaled_depth_bias = desc.SlopeScaledDepthBias;
        capture.state.depth_bias_clamp = desc.DepthBiasClamp;
        capture.state.scissor_enable = desc.ScissorEnable != FALSE;
        raster->Release();
    }

    ID3D11RenderTargetView* rtv = nullptr;
    context->OMGetRenderTargets(1, &rtv, nullptr);
    if (rtv != nullptr) {
        D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
        rtv->GetDesc(&rtv_desc);
        ID3D11Resource* resource = nullptr;
        rtv->GetResource(&resource);
        ID3D11Texture2D* texture = nullptr;
        if (resource != nullptr) resource->QueryInterface(IID_PPV_ARGS(&texture));
        if (texture != nullptr) {
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            capture.before.format = rtv_desc.Format;
            if (PrepareTextureReadback(context, texture, rtv_desc.Format, &capture.before)) {
                capture.state.rtv_format = rtv_desc.Format;
                capture.state.rtv_width = desc.Width;
                capture.state.rtv_height = desc.Height;
                capture.state.rtv_ok = true;
            }
            texture->Release();
        }
        if (resource != nullptr) resource->Release();
        rtv->Release();
    }
    return true;
}

inline void EndDeferredDrawCapture(ID3D11DeviceContext* context) {
    std::lock_guard<std::mutex> lock(DeferredCaptureMutex());
    DeferredDrawCapture& capture = DeferredCaptureState();
    if (!capture.active || capture.recorder != context || capture.finished_recording) return;
    ID3D11RenderTargetView* rtv = nullptr;
    context->OMGetRenderTargets(1, &rtv, nullptr);
    if (rtv != nullptr) {
        D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
        rtv->GetDesc(&rtv_desc);
        ID3D11Resource* resource = nullptr;
        rtv->GetResource(&resource);
        ID3D11Texture2D* texture = nullptr;
        if (resource != nullptr) resource->QueryInterface(IID_PPV_ARGS(&texture));
        if (texture != nullptr) {
            const uint32_t mip =
                rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                    ? rtv_desc.Texture2DArray.MipSlice
                    : (rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D
                           ? rtv_desc.Texture2D.MipSlice
                           : 0u);
            const uint32_t slice =
                rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                    ? rtv_desc.Texture2DArray.FirstArraySlice
                    : 0u;
            PrepareTextureReadback(context, texture, rtv_desc.Format, &capture.after,
                                   mip, slice);
            texture->Release();
        }
        if (resource != nullptr) resource->Release();
        rtv->Release();
    }
    capture.finished_recording = true;
}

inline void AbandonDeferredDrawCapture(ID3D11DeviceContext* context) {
    std::lock_guard<std::mutex> lock(DeferredCaptureMutex());
    DeferredDrawCapture& capture = DeferredCaptureState();
    if (!capture.active || capture.recorder != context) return;
    ReleaseDeferredCapture(&capture);
    DeferredCaptureClaimed().store(false);
}

inline void CompleteDeferredDrawCapture(ID3D11DeviceContext* context,
                                        ID3D11CommandList* command_list) {
    std::lock_guard<std::mutex> lock(DeferredCaptureMutex());
    DeferredDrawCapture& capture = DeferredCaptureState();
    if (!capture.active || !capture.finished_recording || capture.command_list == nullptr ||
        capture.command_list != command_list) {
        return;
    }
    if (capture.vb_staging == nullptr ||
        !ReadBufferReadback(context, capture.vb_staging, capture.state.vb_offset,
                            capture.vb_bytes, capture.directory + L"\\vb.bin")) {
        capture.state.vb_bytes = 0;
    }
    if (capture.ib_staging == nullptr ||
        !ReadBufferReadback(context, capture.ib_staging, capture.state.ib_offset,
                            capture.ib_bytes, capture.directory + L"\\ib.bin")) {
        capture.state.ib_bytes = 0;
    }
    uint32_t constant_buffers_written = 0;
    for (const auto& constant_buffer : capture.constant_buffers) {
        if (ReadBufferReadback(context, constant_buffer.staging, 0, constant_buffer.bytes,
                               capture.directory + L"\\" + constant_buffer.file_name)) {
            ++constant_buffers_written;
        } else if (constant_buffer.stage == 0) {
            capture.state.vs_cb_bytes[constant_buffer.slot] = 0;
        } else {
            capture.state.ps_cb_bytes[constant_buffer.slot] = 0;
        }
    }
    if (!ReadTextureReadback(context, &capture.texture,
                             capture.directory + L"\\texture.bin")) {
        capture.state.texture_ok = false;
    }
    if (!ReadTextureReadback(context, &capture.before,
                             capture.directory + L"\\rtv_before.bin")) {
        capture.state.rtv_ok = false;
    }
    if (!ReadTextureReadback(context, &capture.after,
                             capture.directory + L"\\rtv_after.bin")) {
        capture.state.rtv_ok = false;
    }
    // The manifest is written only after ExecuteCommandList has completed, so a
    // captured directory never advertises data that was still queued.
    WriteFullDrawManifest(capture.state);
    char status[256] = {};
    std::snprintf(status, sizeof(status),
                  "draw_index=%u finished=1 executed=1 blend=%d src_blend=%u "
                  "dest_blend=%u blend_op=%u blend_factor=%.3f,%.3f,%.3f,%.3f "
                  "constant_buffers=%u\n",
                  capture.state.ordinal, capture.state.blend_enable ? 1 : 0,
                  static_cast<unsigned>(capture.state.src_blend),
                  static_cast<unsigned>(capture.state.dest_blend),
                  static_cast<unsigned>(capture.state.blend_op),
                  capture.state.blend_factor[0], capture.state.blend_factor[1],
                  capture.state.blend_factor[2], capture.state.blend_factor[3],
                  constant_buffers_written);
    WriteRawFile(capture.directory + L"\\deferred_status.txt", status, std::strlen(status));
    ReleaseDeferredCapture(&capture);
    DeferredCaptureClaimed().store(false);
}

inline void AttachDeferredCommandList(ID3D11DeviceContext* context,
                                      ID3D11CommandList* command_list) {
    std::lock_guard<std::mutex> lock(DeferredCaptureMutex());
    DeferredDrawCapture& capture = DeferredCaptureState();
    if (!capture.active || capture.recorder != context || capture.command_list != nullptr) return;
    if (command_list == nullptr) {
        ReleaseDeferredCapture(&capture);
        DeferredCaptureClaimed().store(false);
        return;
    }
    capture.command_list = command_list;
    capture.command_list->AddRef();
}

struct DrawLogPathState {
    std::wstring path;
};

inline DrawLogPathState& DrawLogPathStorage() {
    static DrawLogPathState state;
    return state;
}

inline std::atomic<bool>& DrawLogPathInitialized() {
    static std::atomic<bool> initialized{false};
    return initialized;
}

inline std::mutex& DrawLogPathInitMutex() {
    static std::mutex mutex;
    return mutex;
}

inline const std::wstring& DrawLogPath() {
    if (!DrawLogPathInitialized().load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(DrawLogPathInitMutex());
        if (!DrawLogPathInitialized().load(std::memory_order_relaxed)) {
            wchar_t buffer[MAX_PATH] = {};
            const DWORD length =
                GetEnvironmentVariableW(L"VULTRA_DRAW_CAPTURE", buffer,
                                        MAX_PATH);
            DrawLogPathStorage().path =
                length > 0 && length < MAX_PATH ? std::wstring(buffer)
                                                : std::wstring();
            DrawLogPathInitialized().store(true, std::memory_order_release);
        }
    }
    return DrawLogPathStorage().path;
}

// Test-only: callers must be quiescent (no concurrent LogDraw).
inline void ResetDrawLogPathCacheForTests() {
    std::lock_guard<std::mutex> lock(DrawLogPathInitMutex());
    DrawLogPathStorage().path.clear();
    DrawLogPathInitialized().store(false, std::memory_order_release);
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

inline std::atomic<uint32_t>& DrawOrdinal() {
    static std::atomic<uint32_t> ordinal{0};
    return ordinal;
}

inline std::wstring FrameEventPath() {
    wchar_t path[MAX_PATH] = {};
    DWORD length = GetEnvironmentVariableW(L"VULTRA_FRAME_EVENTS", path,
                                           MAX_PATH);
    if (length > 0 && length < MAX_PATH) return path;
    length = GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_DIR", path, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        return std::wstring(path) + L"\\frame_events.txt";
    }
    return {};
}

inline void WriteFrameEvent(const char* line) {
    const std::wstring path = FrameEventPath();
    if (path.empty()) return;
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line, static_cast<DWORD>(std::strlen(line)), &written,
              nullptr);
    CloseHandle(file);
}

// Per-frame draw ordinal used only by replacement matching. It is reset by the
// wrapped Present/Present1 so the same draw ordinal can match every frame.
inline bool LiveRenderFrameLogEnabled();
inline bool ReplacementConfigured();
inline bool FrameResetTrackingEnabled();

inline std::atomic<uint32_t>& FrameDrawOrdinal() {
    static std::atomic<uint32_t> ordinal{0};
    return ordinal;
}

inline bool FrameResetTrackingEnabled() {
    static const bool enabled =
        ReplacementConfigured() || LiveRenderFrameLogEnabled();
    return enabled;
}

inline uint32_t NextFrameDrawOrdinal(ID3D11DeviceContext* context) {
    (void)context;
    if (FrameResetTrackingEnabled() && FrameResetEvent() == nullptr) {
        static bool logged = false;
        if (!logged && LiveRenderFrameLogEnabled()) {
            char line[80] = {};
            std::snprintf(line, sizeof(line),
                          "postdraw-frame-event-unavailable error=%lu\n",
                          static_cast<unsigned long>(FrameResetEventError()));
            WriteDrawLine(line);
            logged = true;
        }
    } else if (FrameResetTrackingEnabled() && ConsumeFrameReset()) {
        FrameDrawOrdinal().store(0, std::memory_order_relaxed);
        if (LiveRenderFrameLogEnabled()) {
            WriteDrawLine("postdraw-frame-reset\n");
        }
    }
    return FrameDrawOrdinal().fetch_add(1, std::memory_order_relaxed);
}

inline void ResetFrameDrawOrdinal() {
    FrameDrawOrdinal().store(0, std::memory_order_relaxed);
}

inline uint32_t DrawLogLimit() {
    static const uint32_t limit = []() {
        wchar_t text[16] = {};
        const DWORD length =
            GetEnvironmentVariableW(L"VULTRA_DRAW_CAPTURE_LIMIT", text, 16);
        if (length > 0 && length < 16) {
            wchar_t* end = nullptr;
            const unsigned long value = wcstoul(text, &end, 10);
            if (end != text && *end == 0 && value > 0) {
                return static_cast<uint32_t>(value);
            }
        }
        return 1000u;
    }();
    return limit;
}

inline void LogDraw(ID3D11DeviceContext* context, uint32_t index, const char* type, UINT count,
                    UINT start, INT base_vertex, UINT instances) {
    if (context == nullptr || DrawLogPath().empty() || index >= DrawLogLimit()) return;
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
    ID3D11RenderTargetView* rtv_views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* log_dsv = nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,
                                rtv_views, &log_dsv);
    uint32_t first_rtv_id = 0;
    uint32_t first_rtv_resource_id = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (rtv_views[i] == nullptr) continue;
        first_rtv_id = RenderTargetId(rtv_views[i]);
        ID3D11Resource* rtv_resource = nullptr;
        rtv_views[i]->GetResource(&rtv_resource);
        if (rtv_resource != nullptr) {
            first_rtv_resource_id = ResourceId(rtv_resource);
            rtv_resource->Release();
        }
        break;
    }
    UINT bound_rtvs = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (rtv_views[i] != nullptr) {
            ++bound_rtvs;
            rtv_views[i]->Release();
        }
    }
    if (log_dsv != nullptr) log_dsv->Release();

    char line[768] = {};
    std::snprintf(
        line, sizeof(line),
        "index=%u type=%s count=%u start=%u base=%d instances=%u rtv=%u "
        "rtv_id=%u rtv_resource_id=%u vs=0x%016llx ps=0x%016llx "
        "topo=%u layout=%p vb=%p stride=%u vb_offset=%u ib=%p ib_format=%u ib_offset=%u "
        "viewport=%.0f,%.0f,%.0fx%.0f\n",
        index, type, count, start, base_vertex, instances, bound_rtvs,
        first_rtv_id, first_rtv_resource_id,
        static_cast<unsigned long long>(LookupShaderHash(vs, true)),
        static_cast<unsigned long long>(LookupShaderHash(ps, false)),
        static_cast<unsigned>(topology), static_cast<void*>(layout),
        static_cast<void*>(vertex_buffer), stride, vertex_offset,
        static_cast<void*>(index_buffer), static_cast<unsigned>(index_format), index_offset,
        viewport.TopLeftX, viewport.TopLeftY, viewport.Width, viewport.Height);
    WriteDrawLine(line);
    if (vs != nullptr) vs->Release();
    if (ps != nullptr) ps->Release();
    if (layout != nullptr) layout->Release();
    if (vertex_buffer != nullptr) vertex_buffer->Release();
    if (index_buffer != nullptr) index_buffer->Release();
}

using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using DrawIndexedInstancedFn =
    void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using DrawAutoFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using DrawIndexedInstancedIndirectFn =
    void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT);
using DrawInstancedIndirectFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*,
                                                         UINT);
using OMSetRenderTargetsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT,
                                                      ID3D11RenderTargetView* const*,
                                                      ID3D11DepthStencilView*);
using VSSetShaderFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11VertexShader*,
                                               ID3D11ClassInstance* const*, UINT);
using IASetVertexBuffersFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT,
                                                      ID3D11Buffer* const*, const UINT*,
                                                      const UINT*);
using ExecuteCommandListFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11CommandList*,
                                                      BOOL);
using FinishCommandListFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, BOOL,
                                                       ID3D11CommandList**);
using ClearRenderTargetViewFn = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4]);
using CopyResourceFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,
                                                ID3D11Resource*, ID3D11Resource*);
using CopySubresourceRegionFn = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11Resource*, UINT, UINT, UINT, UINT,
    ID3D11Resource*, UINT, const D3D11_BOX*);
using ResolveSubresourceFn = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11Resource*, UINT, ID3D11Resource*, UINT,
    DXGI_FORMAT);

// Every patched vtable gets its own original table. A lookup always follows the
// live vtable of the calling context, so an immediate and a deferred context
// cannot consume each other's originals even if their tables are distinct.
struct ContextHookOriginals {
    void** vtable = nullptr;
    DrawIndexedFn draw_indexed = nullptr;
    DrawFn draw = nullptr;
    DrawIndexedInstancedFn draw_indexed_instanced = nullptr;
    DrawInstancedFn draw_instanced = nullptr;
    DrawAutoFn draw_auto = nullptr;
    DrawIndexedInstancedIndirectFn draw_indexed_instanced_indirect = nullptr;
    DrawInstancedIndirectFn draw_instanced_indirect = nullptr;
    OMSetRenderTargetsFn om_set_render_targets = nullptr;
    VSSetShaderFn vs_set_shader = nullptr;
    IASetVertexBuffersFn ia_set_vertex_buffers = nullptr;
    ExecuteCommandListFn execute_command_list = nullptr;
    FinishCommandListFn finish_command_list = nullptr;
    ClearRenderTargetViewFn clear_render_target_view = nullptr;
    CopyResourceFn copy_resource = nullptr;
    CopySubresourceRegionFn copy_subresource_region = nullptr;
    ResolveSubresourceFn resolve_subresource = nullptr;
};

inline std::mutex& HookTableMutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::unordered_map<void**, ContextHookOriginals>& HookTables() {
    static std::unordered_map<void**, ContextHookOriginals> tables;
    return tables;
}

inline ContextHookOriginals* OriginalsForContext(ID3D11DeviceContext* context) {
    if (context == nullptr) return nullptr;
    // Resolve through the live vtable rather than caching by context address.
    // A destroyed context can have its address reused by a different vtable,
    // and a stale context-keyed entry would forward through the wrong
    // original functions.
    void** vtable = *reinterpret_cast<void***>(context);
    static thread_local void** cached_vtable = nullptr;
    static thread_local ContextHookOriginals* cached_originals = nullptr;
    if (vtable == cached_vtable) return cached_originals;
    std::lock_guard<std::mutex> lock(HookTableMutex());
    auto& tables = HookTables();
    const auto table = tables.find(vtable);
    if (table == tables.end()) return nullptr;
    cached_vtable = vtable;
    cached_originals = &table->second;
    return cached_originals;
}

inline void ReportMissingHook(const char* name) {
    char line[96] = {};
    std::snprintf(line, sizeof(line), "hook-missing=%s\n", name);
    WriteDrawLine(line);
}

inline void STDMETHODCALLTYPE HookDraw(ID3D11DeviceContext* context, UINT vertex_count,
                                       UINT start_vertex);
inline void RepatchDrawHooks(ID3D11DeviceContext* context);

inline void STDMETHODCALLTYPE HookVSSetShader(ID3D11DeviceContext* context,
                                              ID3D11VertexShader* shader,
                                              ID3D11ClassInstance* const* instances,
                                              UINT count) {
    RepatchDrawHooks(context);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->vs_set_shader != nullptr) {
        originals->vs_set_shader(context, shader, instances, count);
    } else {
        ReportMissingHook("VSSetShader");
    }
}

inline void STDMETHODCALLTYPE HookIASetVertexBuffers(ID3D11DeviceContext* context, UINT start,
                                                     UINT count, ID3D11Buffer* const* buffers,
                                                     const UINT* strides,
                                                     const UINT* offsets) {
    RepatchDrawHooks(context);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->ia_set_vertex_buffers != nullptr) {
        originals->ia_set_vertex_buffers(context, start, count, buffers, strides, offsets);
    } else {
        ReportMissingHook("IASetVertexBuffers");
    }
}

inline void STDMETHODCALLTYPE HookClearRenderTargetView(
    ID3D11DeviceContext* context, ID3D11RenderTargetView* rtv,
    const FLOAT color[4]) {
    const uint32_t at = DrawOrdinal().load(std::memory_order_relaxed);
    const uint32_t id = RenderTargetId(rtv);
    char line[256] = {};
    std::snprintf(line, sizeof(line),
                  "at_draw=%u event=clear rtv_id=%u color=%.6f,%.6f,%.6f,%.6f\n",
                  at, id, color != nullptr ? color[0] : 0.0f,
                  color != nullptr ? color[1] : 0.0f,
                  color != nullptr ? color[2] : 0.0f,
                  color != nullptr ? color[3] : 0.0f);
    WriteFrameEvent(line);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->clear_render_target_view != nullptr) {
        originals->clear_render_target_view(context, rtv, color);
    }
}

inline void STDMETHODCALLTYPE HookCopyResource(ID3D11DeviceContext* context,
                                               ID3D11Resource* dst,
                                               ID3D11Resource* src) {
    const uint32_t at = DrawOrdinal().load(std::memory_order_relaxed);
    char line[160] = {};
    std::snprintf(line, sizeof(line),
                  "at_draw=%u event=copy_resource dst_id=%u src_id=%u\n", at,
                  ResourceId(dst), ResourceId(src));
    WriteFrameEvent(line);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->copy_resource != nullptr) {
        originals->copy_resource(context, dst, src);
    }
}

inline void STDMETHODCALLTYPE HookCopySubresourceRegion(
    ID3D11DeviceContext* context, ID3D11Resource* dst, UINT dst_subresource,
    UINT dst_x, UINT dst_y, UINT dst_z, ID3D11Resource* src,
    UINT src_subresource, const D3D11_BOX* box) {
    const uint32_t at = DrawOrdinal().load(std::memory_order_relaxed);
    char line[224] = {};
    std::snprintf(
        line, sizeof(line),
        "at_draw=%u event=copy_subresource dst_id=%u dst_sub=%u src_id=%u "
        "src_sub=%u box=%d\n",
        at, ResourceId(dst), dst_subresource, ResourceId(src), src_subresource,
        box != nullptr ? 1 : 0);
    WriteFrameEvent(line);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->copy_subresource_region != nullptr) {
        originals->copy_subresource_region(context, dst, dst_subresource, dst_x,
                                           dst_y, dst_z, src, src_subresource,
                                           box);
    }
}

inline void STDMETHODCALLTYPE HookResolveSubresource(
    ID3D11DeviceContext* context, ID3D11Resource* dst, UINT dst_subresource,
    ID3D11Resource* src, UINT src_subresource, DXGI_FORMAT format) {
    const uint32_t at = DrawOrdinal().load(std::memory_order_relaxed);
    char line[192] = {};
    std::snprintf(line, sizeof(line),
                  "at_draw=%u event=resolve dst_id=%u dst_sub=%u src_id=%u "
                  "src_sub=%u format=%u\n",
                  at, ResourceId(dst), dst_subresource, ResourceId(src),
                  src_subresource, static_cast<unsigned>(format));
    WriteFrameEvent(line);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->resolve_subresource != nullptr) {
        originals->resolve_subresource(context, dst, dst_subresource, src,
                                       src_subresource, format);
    }
}

inline void STDMETHODCALLTYPE HookOMSetRenderTargets(ID3D11DeviceContext* context, UINT count,
                                                     ID3D11RenderTargetView* const* views,
                                                     ID3D11DepthStencilView* depth) {
    RepatchDrawHooks(context);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->om_set_render_targets != nullptr) {
        originals->om_set_render_targets(context, count, views, depth);
    } else {
        ReportMissingHook("OMSetRenderTargets");
    }
}

inline uint32_t NextDrawOrdinal(ID3D11DeviceContext* context) {
    (void)context;
    return DrawOrdinal().fetch_add(1, std::memory_order_relaxed);
}

struct ReplacementCapture;
struct LiveDepthResourceBundle {
    ID3D11Texture2D* texture = nullptr;
    IDXGIResource1* resource = nullptr;
    HANDLE handle = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t vb_offset[3] = {};
    uint32_t vb_size[3] = {};
    uint32_t vb_stride[3] = {};
    uint32_t ib_offset = 0;
    uint32_t ib_size = 0;
    uint32_t cb_offset[4] = {};
    uint32_t cb_size[4] = {};
    void Release() {
        if (handle != nullptr) {
            CloseHandle(handle);
            handle = nullptr;
        }
        if (resource != nullptr) {
            resource->Release();
            resource = nullptr;
        }
        if (texture != nullptr) {
            texture->Release();
            texture = nullptr;
        }
    }
};

struct PostDrawReplacement {
    using DepthReferenceFn = int (*)(const char*, void*, void*, void*, void*,
                                     void*, void*, unsigned, unsigned,
                                     const unsigned*, const unsigned*,
                                     const unsigned*, unsigned, unsigned,
                                     const unsigned*, const unsigned*, unsigned,
                                     unsigned, unsigned, unsigned long long, int,
                                     char*, size_t);
    ID3D11Device* device = nullptr;
    ID3D11Texture2D* target = nullptr;
    ID3D11RenderTargetView* target_rtv = nullptr;
    ID3D11Texture2D* color = nullptr;
    ID3D11Texture2D* flag = nullptr;
    ID3D11ShaderResourceView* color_srv = nullptr;
    ID3D11ShaderResourceView* flag_srv = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* depth = nullptr;
    ID3D11RasterizerState* raster = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth_format = 0;
    bool active = false;
    bool depth_reference = false;
    std::string depth_capture_dir;
    bool aperture_sprite = false;
    std::string aperture_capture_dir;
    uint64_t aperture_luid = 0;
    bool aperture_has_luid = false;
    ID3D11Texture2D* aperture_sprite_texture = nullptr;
    HANDLE aperture_sprite_handle = nullptr;
    HANDLE depth_handle = nullptr;
    ID3D11Texture2D* depth_texture = nullptr;
    HANDLE color_handle = nullptr;
    HANDLE flag_handle = nullptr;
    HANDLE before_handle = nullptr;
    HANDLE reference_handle = nullptr;
    ID3D11Texture2D* before_texture = nullptr;
    ID3D11Texture2D* reference_texture = nullptr;
    LiveDepthResourceBundle* depth_bundle = nullptr;
    DepthReferenceFn depth_reference_fn = nullptr;
    uint64_t depth_luid = 0;

    void Release() {
        if (raster != nullptr) raster->Release();
        if (depth != nullptr) depth->Release();
        if (blend != nullptr) blend->Release();
        if (sampler != nullptr) sampler->Release();
        if (ps != nullptr) ps->Release();
        if (vs != nullptr) vs->Release();
        if (flag_srv != nullptr) flag_srv->Release();
        if (color_srv != nullptr) color_srv->Release();
        if (flag != nullptr) flag->Release();
        if (color != nullptr) color->Release();
        if (depth_bundle != nullptr) {
            depth_bundle->Release();
            delete depth_bundle;
            depth_bundle = nullptr;
        }
        if (depth_handle != nullptr) depth_handle = nullptr;
        if (depth_texture != nullptr) {
            depth_texture->Release();
            depth_texture = nullptr;
        }
        if (color_handle != nullptr) {
            CloseHandle(color_handle);
            color_handle = nullptr;
        }
        if (flag_handle != nullptr) {
            CloseHandle(flag_handle);
            flag_handle = nullptr;
        }
        if (before_handle != nullptr) {
            CloseHandle(before_handle);
            before_handle = nullptr;
        }
        if (reference_handle != nullptr) {
            CloseHandle(reference_handle);
            reference_handle = nullptr;
        }
        if (before_texture != nullptr) {
            before_texture->Release();
            before_texture = nullptr;
        }
        if (reference_texture != nullptr) {
            reference_texture->Release();
            reference_texture = nullptr;
        }
        depth_reference = false;
        depth_reference_fn = nullptr;
        depth_capture_dir.clear();
        if (aperture_sprite_texture != nullptr) {
            aperture_sprite_texture->Release();
            aperture_sprite_texture = nullptr;
        }
        aperture_sprite_handle = nullptr;
        aperture_sprite = false;
        aperture_capture_dir.clear();
        aperture_luid = 0;
        aperture_has_luid = false;
        if (target_rtv != nullptr) target_rtv->Release();
        if (target != nullptr) target->Release();
        if (device != nullptr) device->Release();
        raster = nullptr;
        depth = nullptr;
        blend = nullptr;
        sampler = nullptr;
        ps = nullptr;
        vs = nullptr;
        flag_srv = nullptr;
        color_srv = nullptr;
        flag = nullptr;
        color = nullptr;
        target_rtv = nullptr;
        target = nullptr;
        device = nullptr;
        active = false;
    }
};

inline bool ReplacementConfigured();
inline uint32_t ReplacementIndex();
inline bool LiveRenderEnabled();
inline bool LiveRenderPostDrawEnabled();
inline bool LiveRenderAperturePreflightEnabled();
inline bool LiveRenderApertureSpriteEnabled();
inline bool LiveRenderApertureSpritePerFrameEnabled();
inline ReplacementCapture& ReplacementState();
inline bool ReplacementMatchesDraw(ID3D11DeviceContext* context, UINT index_count,
                                   UINT start_index, INT base_vertex);
inline bool ReplaceCurrentRenderTarget(ID3D11DeviceContext* context);
inline bool PreparePostDrawReplacement(ReplacementCapture* state,
                                       ID3D11DeviceContext* context,
                                       PostDrawReplacement* post,
                                       std::string* error);
inline void ApplyPostDrawReplacement(ID3D11DeviceContext* context,
                                     PostDrawReplacement* post);

// Pure flag predicate for the replacement ordinal source. Exposed for the unit
// truth table; the hot path passes the current environment flags.
inline bool UsePerFrameMatch(bool live, bool postdraw, bool preflight,
                             bool sprite, bool sprite_perframe) {
    return live && postdraw && !preflight && (!sprite || sprite_perframe);
}

inline void STDMETHODCALLTYPE HookDrawIndexed(ID3D11DeviceContext* context, UINT index_count,
                                               UINT start_index, INT base_vertex) {    const uint32_t ordinal = NextDrawOrdinal(context);
    const uint32_t frame_ordinal = NextFrameDrawOrdinal(context);
    LogDraw(context, ordinal, "DrawIndexed", index_count, start_index, base_vertex, 1);
    const bool deferred = context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED;
    if (LiveRenderFrameLogEnabled() && !deferred &&
        ReplacementConfigured() && frame_ordinal == ReplacementIndex()) {
        ID3D11VertexShader* candidate_vs = nullptr;
        ID3D11PixelShader* candidate_ps = nullptr;
        context->VSGetShader(&candidate_vs, nullptr, nullptr);
        context->PSGetShader(&candidate_ps, nullptr, nullptr);
        const uint64_t candidate_vs_hash =
            LookupShaderHash(candidate_vs, true);
        const uint64_t candidate_ps_hash =
            LookupShaderHash(candidate_ps, false);
        if (candidate_vs != nullptr) candidate_vs->Release();
        if (candidate_ps != nullptr) candidate_ps->Release();
        char candidate_line[192] = {};
        std::snprintf(
            candidate_line, sizeof(candidate_line),
            "postdraw-candidate frame=%u global=%u count=%u start=%u base=%d vs=0x%016llx ps=0x%016llx\n",
            frame_ordinal, ordinal, index_count, start_index, base_vertex,
            static_cast<unsigned long long>(candidate_vs_hash),
            static_cast<unsigned long long>(candidate_ps_hash));
        WriteDrawLine(candidate_line);
    }
    // Per-frame matching is only for the opt-in live post-draw path. The older
    // pre-draw replacement stays once-per-process, as before this increment.
    // The Aperture preflight is a test-only second-title probe and deliberately
    // matches the global draw ordinal. The Aperture sprite path matches the
    // global ordinal by default; VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME=1
    // switches it to the within-frame ordinal so the sprite replacement is
    // attempted on every frame (the shader/argument gate and the live checksum
    // still apply to each match, so a changed sprite is discarded).
    const bool per_frame_match = UsePerFrameMatch(
        LiveRenderEnabled(), LiveRenderPostDrawEnabled(),
        LiveRenderAperturePreflightEnabled(), LiveRenderApertureSpriteEnabled(),
        LiveRenderApertureSpritePerFrameEnabled());
    const uint32_t match_ordinal = per_frame_match ? frame_ordinal : ordinal;
    const bool replacement_match =
        !deferred && ReplacementConfigured() &&
        match_ordinal == ReplacementIndex() &&
        ReplacementMatchesDraw(context, index_count, start_index, base_vertex);
    PostDrawReplacement postdraw;
    bool postdraw_prepared = false;
    if (replacement_match && LiveRenderEnabled() && LiveRenderPostDrawEnabled()) {
        std::string postdraw_error;
        postdraw_prepared = PreparePostDrawReplacement(
            &ReplacementState(), context, &postdraw, &postdraw_error);
        if (!postdraw_prepared) {
            postdraw.Release();
            if (!postdraw_error.empty()) {
                WriteDrawLine(("postdraw-error=" + postdraw_error + "\n").c_str());
            }
        }
    } else if (replacement_match && ReplaceCurrentRenderTarget(context)) {
        WriteDrawLine("replace-skip\n");
        return;
    }
    const bool full =
        deferred ? BeginDeferredDrawCapture(context, ordinal, true, index_count,
                                            start_index, base_vertex)
                 : BeginFullDrawCapture(context, ordinal, true, index_count,
                                        start_index, base_vertex);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->draw_indexed != nullptr) {
        originals->draw_indexed(context, index_count, start_index, base_vertex);
    } else {
        ReportMissingHook("DrawIndexed");
    }
    if (postdraw_prepared) {
        char frame_line[64] = {};
        std::snprintf(frame_line, sizeof(frame_line),
                      "postdraw-frame=%u global=%u\n", frame_ordinal, ordinal);
        WriteDrawLine(frame_line);
        ApplyPostDrawReplacement(context, &postdraw);
    }
    if (full) {
        if (deferred) {
            EndDeferredDrawCapture(context);
        } else {
            EndFullDrawCapture(context);
        }
    }
}

inline void STDMETHODCALLTYPE HookDraw(ID3D11DeviceContext* context, UINT vertex_count,
                                       UINT start_vertex) {
    const uint32_t ordinal = NextDrawOrdinal(context);
    (void)NextFrameDrawOrdinal(context);
    LogDraw(context, ordinal, "Draw", vertex_count, start_vertex, 0, 1);
    const bool deferred = context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED;
    const bool full =
        deferred ? BeginDeferredDrawCapture(context, ordinal, false, vertex_count,
                                            start_vertex, 0)
                 : BeginFullDrawCapture(context, ordinal, false, vertex_count,
                                        start_vertex, 0);
    ContextHookOriginals* originals = OriginalsForContext(context);
    ID3D11Query* occlusion = nullptr;
    if (full && !deferred && DrawOcclusionRequested()) {
        ID3D11Device* device = nullptr;
        context->GetDevice(&device);
        if (device != nullptr) {
            D3D11_QUERY_DESC query_desc{D3D11_QUERY_OCCLUSION, 0};
            if (SUCCEEDED(device->CreateQuery(&query_desc, &occlusion))) {
                context->Begin(occlusion);
            } else {
                occlusion = nullptr;
            }
            device->Release();
        }
    }
    if (originals != nullptr && originals->draw != nullptr) {
        originals->draw(context, vertex_count, start_vertex);
    } else {
        ReportMissingHook("Draw");
    }
    if (occlusion != nullptr) {
        context->End(occlusion);
        UINT64 samples = 0;
        while (context->GetData(occlusion, &samples, sizeof(samples), 0) == S_FALSE) {
        }
        g_full_draw.occlusion_samples = samples;
        occlusion->Release();
    }
    if (full) {
        if (deferred) {
            EndDeferredDrawCapture(context);
        } else {
            EndFullDrawCapture(context);
        }
    }
}

inline void STDMETHODCALLTYPE HookDrawIndexedInstanced(ID3D11DeviceContext* context,
                                                       UINT index_count, UINT instance_count,
                                                       UINT start_index, INT base_vertex,
                                                       UINT start_instance) {
    const uint32_t ordinal = NextDrawOrdinal(context);
    (void)NextFrameDrawOrdinal(context);
    LogDraw(context, ordinal, "DrawIndexedInstanced", index_count, start_index, base_vertex,
            instance_count);
    const bool deferred = context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED;
    if (deferred) WriteDrawLine("defer-unsupported-instanced\n");
    const bool full = !deferred && BeginFullDrawCapture(
        context, ordinal, true, index_count, start_index, base_vertex,
        instance_count, start_instance, true);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->draw_indexed_instanced != nullptr) {
        originals->draw_indexed_instanced(context, index_count, instance_count,
                                          start_index, base_vertex, start_instance);
    } else {
        ReportMissingHook("DrawIndexedInstanced");
    }
    if (full) EndFullDrawCapture(context);
}

inline void STDMETHODCALLTYPE HookDrawInstanced(ID3D11DeviceContext* context,
                                                UINT vertex_count, UINT instance_count,
                                                UINT start_vertex, UINT start_instance) {
    const uint32_t ordinal = NextDrawOrdinal(context);
    (void)NextFrameDrawOrdinal(context);
    LogDraw(context, ordinal, "DrawInstanced", vertex_count, start_vertex, 0, instance_count);
    const bool deferred = context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED;
    if (deferred) WriteDrawLine("defer-unsupported-instanced\n");
    const bool full = !deferred && BeginFullDrawCapture(
        context, ordinal, false, vertex_count, start_vertex, 0, instance_count,
        start_instance, true);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->draw_instanced != nullptr) {
        originals->draw_instanced(context, vertex_count, instance_count, start_vertex,
                                  start_instance);
    } else {
        ReportMissingHook("DrawInstanced");
    }
    if (full) EndFullDrawCapture(context);
}

inline void STDMETHODCALLTYPE HookDrawAuto(ID3D11DeviceContext* context) {
    const uint32_t ordinal = NextDrawOrdinal(context);
    (void)NextFrameDrawOrdinal(context);
    LogDraw(context, ordinal, "DrawAuto", 0, 0, 0, 1);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->draw_auto != nullptr) {
        originals->draw_auto(context);
    } else {
        ReportMissingHook("DrawAuto");
    }
}

inline void STDMETHODCALLTYPE HookDrawIndexedInstancedIndirect(ID3D11DeviceContext* context,
                                                               ID3D11Buffer* arguments,
                                                               UINT offset) {
    const uint32_t ordinal = NextDrawOrdinal(context);
    (void)NextFrameDrawOrdinal(context);
    LogDraw(context, ordinal, "DrawIndexedInstancedIndirect", 0, offset, 0, 1);
    const bool full = BeginFullDrawCapture(
        context, ordinal, true, 0, 0, 0, 1, 0, true, arguments, offset);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->draw_indexed_instanced_indirect != nullptr) {
        originals->draw_indexed_instanced_indirect(context, arguments, offset);
    } else {
        ReportMissingHook("DrawIndexedInstancedIndirect");
    }
    if (full) EndFullDrawCapture(context);
}

inline void STDMETHODCALLTYPE HookDrawInstancedIndirect(ID3D11DeviceContext* context,
                                                        ID3D11Buffer* arguments, UINT offset) {
    const uint32_t ordinal = NextDrawOrdinal(context);
    (void)NextFrameDrawOrdinal(context);
    LogDraw(context, ordinal, "DrawInstancedIndirect", 0, offset, 0, 1);
    const bool full = BeginFullDrawCapture(
        context, ordinal, false, 0, 0, 0, 1, 0, true, arguments, offset);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->draw_instanced_indirect != nullptr) {
        originals->draw_instanced_indirect(context, arguments, offset);
    } else {
        ReportMissingHook("DrawInstancedIndirect");
    }
    if (full) EndFullDrawCapture(context);
}

inline void STDMETHODCALLTYPE HookExecuteCommandList(ID3D11DeviceContext* context,
                                                     ID3D11CommandList* command_list,
                                                     BOOL restore_state) {
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals == nullptr || originals->execute_command_list == nullptr) {
        ReportMissingHook("ExecuteCommandList");
        return;
    }
    originals->execute_command_list(context, command_list, restore_state);
    CompleteDeferredDrawCapture(context, command_list);
}

inline HRESULT STDMETHODCALLTYPE HookFinishCommandList(ID3D11DeviceContext* context,
                                                       BOOL restore_state,
                                                       ID3D11CommandList** command_list) {
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals == nullptr || originals->finish_command_list == nullptr) {
        ReportMissingHook("FinishCommandList");
        return E_FAIL;
    }
    const HRESULT hr =
        originals->finish_command_list(context, restore_state, command_list);
    if (SUCCEEDED(hr)) {
        AttachDeferredCommandList(context,
                                  command_list != nullptr ? *command_list : nullptr);
    } else {
        AbandonDeferredDrawCapture(context);
    }
    return hr;
}

inline ContextHookOriginals* EnsureHookTable(void** vtable, bool* created = nullptr) {
    if (created != nullptr) *created = false;
    if (vtable == nullptr) return nullptr;
    std::lock_guard<std::mutex> lock(HookTableMutex());
    auto& tables = HookTables();
    const auto found = tables.find(vtable);
    if (found != tables.end()) return &found->second;
    ContextHookOriginals originals;
    originals.vtable = vtable;
    ContextHookOriginals* inserted =
        &tables.emplace(vtable, std::move(originals)).first->second;
    if (created != nullptr) *created = true;
    return inserted;
}

// Callers hold HookTableMutex. The equality check keeps the common
// already-patched state syscall-free (no VirtualProtect on every state set).
template <typename Fn>
inline bool PatchHookSlot(void** vtable, size_t index, Fn hook, Fn* original) {
    if (vtable[index] == reinterpret_cast<void*>(hook)) return false;
    DWORD old_protection = 0;
    if (!VirtualProtect(&vtable[index], sizeof(void*), PAGE_READWRITE, &old_protection)) {
        return false;
    }
    bool replaced = false;
    const Fn current = reinterpret_cast<Fn>(vtable[index]);
    if (current != hook && current != nullptr) {
        *original = current;
        vtable[index] = reinterpret_cast<void*>(hook);
        replaced = true;
    }
    VirtualProtect(&vtable[index], sizeof(void*), old_protection, &old_protection);
    if (replaced) {
        FlushInstructionCache(GetCurrentProcess(), &vtable[index], sizeof(void*));
    }
    return replaced;
}

inline bool HookSlotsComplete(void** vtable) {
    return vtable[12] == reinterpret_cast<void*>(&HookDrawIndexed) &&
           vtable[13] == reinterpret_cast<void*>(&HookDraw) &&
           vtable[20] == reinterpret_cast<void*>(&HookDrawIndexedInstanced) &&
           vtable[21] == reinterpret_cast<void*>(&HookDrawInstanced) &&
           vtable[38] == reinterpret_cast<void*>(&HookDrawAuto) &&
           vtable[39] == reinterpret_cast<void*>(&HookDrawIndexedInstancedIndirect) &&
           vtable[40] == reinterpret_cast<void*>(&HookDrawInstancedIndirect) &&
           vtable[11] == reinterpret_cast<void*>(&HookVSSetShader) &&
           vtable[18] == reinterpret_cast<void*>(&HookIASetVertexBuffers) &&
           vtable[33] == reinterpret_cast<void*>(&HookOMSetRenderTargets) &&
           vtable[58] == reinterpret_cast<void*>(&HookExecuteCommandList) &&
           vtable[114] == reinterpret_cast<void*>(&HookFinishCommandList) &&
           vtable[46] == reinterpret_cast<void*>(&HookCopySubresourceRegion) &&
           vtable[47] == reinterpret_cast<void*>(&HookCopyResource) &&
           vtable[50] == reinterpret_cast<void*>(&HookClearRenderTargetView) &&
           vtable[57] == reinterpret_cast<void*>(&HookResolveSubresource);
}

inline bool PatchAllHookSlots(void** vtable, ContextHookOriginals* originals) {
    bool changed = false;
    changed |= PatchHookSlot(vtable, 12, &HookDrawIndexed, &originals->draw_indexed);
    changed |= PatchHookSlot(vtable, 13, &HookDraw, &originals->draw);
    changed |= PatchHookSlot(vtable, 20, &HookDrawIndexedInstanced,
                             &originals->draw_indexed_instanced);
    changed |= PatchHookSlot(vtable, 21, &HookDrawInstanced, &originals->draw_instanced);
    changed |= PatchHookSlot(vtable, 38, &HookDrawAuto, &originals->draw_auto);
    changed |= PatchHookSlot(vtable, 39, &HookDrawIndexedInstancedIndirect,
                             &originals->draw_indexed_instanced_indirect);
    changed |= PatchHookSlot(vtable, 40, &HookDrawInstancedIndirect,
                             &originals->draw_instanced_indirect);
    changed |= PatchHookSlot(vtable, 11, &HookVSSetShader, &originals->vs_set_shader);
    changed |= PatchHookSlot(vtable, 18, &HookIASetVertexBuffers,
                             &originals->ia_set_vertex_buffers);
    changed |= PatchHookSlot(vtable, 33, &HookOMSetRenderTargets,
                             &originals->om_set_render_targets);
    changed |= PatchHookSlot(vtable, 58, &HookExecuteCommandList,
                             &originals->execute_command_list);
    changed |= PatchHookSlot(vtable, 114, &HookFinishCommandList,
                             &originals->finish_command_list);
    changed |= PatchHookSlot(vtable, 46, &HookCopySubresourceRegion,
                             &originals->copy_subresource_region);
    changed |= PatchHookSlot(vtable, 47, &HookCopyResource,
                             &originals->copy_resource);
    changed |= PatchHookSlot(vtable, 50, &HookClearRenderTargetView,
                             &originals->clear_render_target_view);
    changed |= PatchHookSlot(vtable, 57, &HookResolveSubresource,
                             &originals->resolve_subresource);
    return changed;
}

inline void RepatchDrawHooks(ID3D11DeviceContext* context) {
    if (context == nullptr) return;
    void** vtable = *reinterpret_cast<void***>(context);
    if (vtable == nullptr) return;
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals == nullptr) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(HookTableMutex());
        changed = PatchAllHookSlots(vtable, originals);
    }
    static std::atomic<uint32_t> repatched{0};
    if (changed && repatched.fetch_add(1, std::memory_order_relaxed) == 0) {
        WriteDrawLine("draw-hooks-repatched\n");
    }
}

inline bool FullDrawCaptureConfigured() {
    wchar_t directory[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_DIR", directory, MAX_PATH);
    return length > 0 && length < MAX_PATH;
}

inline bool ReadWholeFileW(const std::wstring& path, std::vector<uint8_t>* data) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) != FALSE && size.QuadPart >= 0 &&
              size.QuadPart <= 64ll * 1024 * 1024;
    if (ok) {
        data->resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        ok = data->empty() ||
             (ReadFile(file, data->data(), static_cast<DWORD>(data->size()), &read, nullptr) !=
                  FALSE &&
              read == data->size());
    }
    CloseHandle(file);
    return ok;
}

inline std::string WideToUtf8(const wchar_t* wide) {
    if (wide == nullptr) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, result.data(), size, nullptr, nullptr);
    result.resize(static_cast<size_t>(size - 1));
    return result;
}

struct ReplacementCapture {
    std::mutex mutex;
    std::mutex preload_mutex;
    bool attempted = false;
    bool ok = false;
    std::string directory;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    uint32_t topology = 0;
    bool ia_metadata = false;
    uint32_t stride = 0;
    uint32_t vb_offset = 0;
    uint32_t ib_format = 0;
    uint32_t ib_offset = 0;
    bool scissor_enable = false;
    int32_t scissor_left = 0;
    int32_t scissor_top = 0;
    int32_t scissor_right = 0;
    int32_t scissor_bottom = 0;
    uint64_t vs_hash = 0;
    uint64_t ps_hash = 0;
    uint64_t expected_checksum = 0;
    GpuChecksum expected_gpu_checksum;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    std::vector<uint8_t> pixels;
    // Must be the last member: its destructor waits for the async worker, which
    // may still write the fields above.
    std::future<void> preload_future;
};

inline ReplacementCapture& ReplacementState() {
    static ReplacementCapture state;
    return state;
}

inline bool ReplacementConfigured() {
    wchar_t directory[MAX_PATH] = {};
    wchar_t index[16] = {};
    if (GetEnvironmentVariableW(L"VULTRA_DRAW_REPLACE_DIR", directory, MAX_PATH) == 0 ||
        GetEnvironmentVariableW(L"VULTRA_DRAW_REPLACE_INDEX", index, 16) == 0) {
        return false;
    }
    wchar_t* end = nullptr;
    const unsigned long value = wcstoul(index, &end, 10);
    return end != nullptr && *end == L'\0' && value <= 100000;
}

inline uint32_t ReplacementIndex() {
    wchar_t text[16] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_REPLACE_INDEX", text, 16);
    return length > 0 && length < 16 ? static_cast<uint32_t>(wcstoul(text, nullptr, 10)) : 0u;
}

inline bool ReplacementControlEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_REPLACE_CONTROL", text, 8);
    return length > 0 && length < 8 && text[0] == L'1';
}

inline uint64_t Fnv1a(const uint8_t* data, size_t size);

inline bool LoadReplacementCapture(ReplacementCapture* state) {
    wchar_t directory[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_DRAW_REPLACE_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;
    const std::wstring root(directory);
    state->directory = WideToUtf8(directory);
    std::vector<uint8_t> manifest_bytes;
    if (!ReadWholeFileW(root + L"\\manifest.txt", &manifest_bytes)) return false;
    const std::string manifest(manifest_bytes.begin(), manifest_bytes.end());
    const auto value = [&manifest](const char* key, uint32_t* out) {
        const std::string token = std::string(key) + "=";
        const auto position = manifest.find(token);
        if (position == std::string::npos) return false;
        if (position > 0 &&
            !std::isspace(static_cast<unsigned char>(manifest[position - 1]))) {
            return false;
        }
        const std::string rest = manifest.substr(position + token.size());
        size_t consumed = 0;
        try {
            const unsigned long parsed = std::stoul(rest, &consumed);
            if (consumed == 0 ||
                (consumed < rest.size() &&
                 !std::isspace(static_cast<unsigned char>(rest[consumed])))) {
                return false;
            }
            *out = static_cast<uint32_t>(parsed);
        } catch (...) {
            return false;
        }
        return true;
    };
    if (!value("rtv_width", &state->width) || !value("rtv_height", &state->height) ||
        !value("rtv_format", &state->format) || !value("index_count", &state->index_count) ||
        !value("start_index", &state->start_index)) {
        return false;
    }
    uint32_t base_vertex = 0;
    if (!value("base_vertex", &base_vertex)) return false;
    state->base_vertex = static_cast<int32_t>(base_vertex);
    uint32_t captured_stride = 0;
    uint32_t captured_vb_offset = 0;
    uint32_t captured_ib_format = 0;
    uint32_t captured_ib_offset = 0;
    if (value("stride", &captured_stride) &&
        value("vb_offset", &captured_vb_offset) &&
        value("ib_format", &captured_ib_format) &&
        value("ib_offset", &captured_ib_offset)) {
        state->stride = captured_stride;
        state->vb_offset = captured_vb_offset;
        state->ib_format = captured_ib_format;
        state->ib_offset = captured_ib_offset;
        state->ia_metadata = true;
    }
    uint32_t scissor = 0;
    if (!value("topology", &state->topology)) {
        return false;
    }
    const auto scissor_token = manifest.find("scissor=");
    const bool has_scissor =
        scissor_token != std::string::npos &&
        (scissor_token == 0 ||
         std::isspace(static_cast<unsigned char>(manifest[scissor_token - 1])));
    if (has_scissor) {
        if (!value("scissor", &scissor) || scissor > 1) {
            return false;
        }
        state->scissor_enable = scissor != 0;
    } else {
        // Legacy manifests predate scissor capture and are full-target only.
        WriteDrawLine("replace-legacy-manifest\n");
        state->scissor_enable = false;
    }
    if (manifest.find("type=DrawIndexed ") == std::string::npos) return false;
    const auto parse_hash = [&manifest](const char* key, uint64_t* out) {
        const std::string token = std::string(" ") + key + "=0x";
        const auto position = manifest.find(token);
        if (position == std::string::npos) return false;
        const std::string rest = manifest.substr(position + token.size());
        size_t consumed = 0;
        try {
            const unsigned long long parsed = std::stoull(rest, &consumed, 16);
            if (consumed == 0 ||
                (consumed < rest.size() &&
                 !std::isspace(static_cast<unsigned char>(rest[consumed])))) {
                return false;
            }
            *out = parsed;
        } catch (...) {
            return false;
        }
        return true;
    };
    if (!parse_hash("vs", &state->vs_hash) || !parse_hash("ps", &state->ps_hash)) {
        return false;
    }
    if (state->index_count == 0) return false;
    const auto viewport = manifest.find("viewport=");
    if (viewport == std::string::npos ||
        sscanf_s(manifest.c_str() + viewport + 9, "%f,%f,%fx%f", &state->viewport_x,
                 &state->viewport_y, &state->viewport_width,
                 &state->viewport_height) != 4) {
        return false;
    }
    if (state->viewport_x != 0.0f || state->viewport_y != 0.0f ||
        state->viewport_width != static_cast<float>(state->width) ||
        state->viewport_height != static_cast<float>(state->height)) {
        return false;
    }
    const auto scissor_rect = manifest.find("scissor_rect=");
    if (scissor_rect == std::string::npos) {
        if (state->scissor_enable) return false;
        state->scissor_left = 0;
        state->scissor_top = 0;
        state->scissor_right = static_cast<int32_t>(state->width);
        state->scissor_bottom = static_cast<int32_t>(state->height);
    } else {
        int consumed = 0;
        if (sscanf_s(manifest.c_str() + scissor_rect + 13, "%d,%d,%d,%d%n",
                     &state->scissor_left, &state->scissor_top,
                     &state->scissor_right, &state->scissor_bottom,
                     &consumed) != 4) {
            return false;
        }
        const char* tail = manifest.c_str() + scissor_rect + 13 + consumed;
        if (*tail != '\0' &&
            !std::isspace(static_cast<unsigned char>(*tail))) {
            return false;
        }
    }
    if (state->scissor_enable &&
        (state->scissor_left != 0 || state->scissor_top != 0 ||
         state->scissor_right != static_cast<int32_t>(state->width) ||
         state->scissor_bottom != static_cast<int32_t>(state->height))) {
        // The replacement uploads the full target, so a partial scissor would
        // overwrite pixels the real draw would not touch.
        return false;
    }
    if (state->format != 28 && state->format != 29) return false;
    if (!ReadWholeFileW(root + L"\\rtv_after.bin", &state->pixels)) return false;
    if (state->pixels.size() != static_cast<size_t>(state->width) * state->height * 4) {
        return false;
    }
    state->expected_checksum = Fnv1a(state->pixels.data(), state->pixels.size());
    state->expected_gpu_checksum =
        ComputeGpuChecksum(state->pixels.data(), state->pixels.size());
    state->ok = true;
    return true;
}

inline void PreloadReplacementWorker(ReplacementCapture* state) {
    std::lock_guard<std::mutex> lock(state->mutex);
    if (state->attempted) return;
    state->attempted = true;
    LoadReplacementCapture(state);
}

inline bool EnsureReplacementLoaded(ReplacementCapture* state) {
    {
        std::lock_guard<std::mutex> preload_lock(state->preload_mutex);
        if (state->preload_future.valid()) state->preload_future.wait();
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    if (state->attempted) return state->ok;
    state->attempted = true;
    return LoadReplacementCapture(state);
}

// Optional preload at device creation, before the first draw. Value 1 loads
// synchronously; "async" or "2" starts a worker that overlaps file I/O and
// checksum preparation with game/device startup. The first draw waits for it.
inline void PreloadReplacementIfRequested() {
    wchar_t text[16] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_DRAW_REPLACE_PRELOAD", text, 16);
    if (length == 0 || length >= 16) return;
    ReplacementCapture& state = ReplacementState();
    if (length == 2 && text[0] == L'2' && text[1] == L'\0') {
        try {
            std::lock_guard<std::mutex> lock(state.preload_mutex);
            state.preload_future = std::async(
                std::launch::async, PreloadReplacementWorker, &state);
            WriteDrawLine("replace-preload-async\n");
        } catch (...) {
            WriteDrawLine("replace-preload-failed\n");
        }
        return;
    }
    if (_wcsicmp(text, L"async") == 0) {
        try {
            std::lock_guard<std::mutex> lock(state.preload_mutex);
            state.preload_future = std::async(
                std::launch::async, PreloadReplacementWorker, &state);
            WriteDrawLine("replace-preload-async\n");
        } catch (...) {
            WriteDrawLine("replace-preload-failed\n");
        }
        return;
    }
    if (length != 1 || text[0] != L'1') return;
    try {
        if (EnsureReplacementLoaded(&state)) {
            WriteDrawLine("replace-preloaded\n");
        } else {
            WriteDrawLine("replace-preload-failed\n");
        }
    } catch (...) {
        WriteDrawLine("replace-preload-failed\n");
    }
}

inline bool ReplacementMatchesDraw(ID3D11DeviceContext* context, UINT index_count,
                                   UINT start_index, INT base_vertex) {
    ReplacementCapture& state = ReplacementState();
    if (!EnsureReplacementLoaded(&state)) {
        WriteDrawLine("replace-load-failed\n");
        return false;
    }
    if (index_count != state.index_count || start_index != state.start_index ||
        base_vertex != state.base_vertex) {
        WriteDrawLine("replace-args-mismatch\n");
        return false;
    }
    UINT viewport_count = 1;
    D3D11_VIEWPORT viewport{};
    context->RSGetViewports(&viewport_count, &viewport);
    if (viewport_count != 1 || viewport.TopLeftX != state.viewport_x ||
        viewport.TopLeftY != state.viewport_y ||
        viewport.Width != state.viewport_width ||
        viewport.Height != state.viewport_height) {
        WriteDrawLine("replace-viewport-mismatch\n");
        return false;
    }
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    context->IAGetPrimitiveTopology(&topology);
    if (static_cast<uint32_t>(topology) != state.topology) {
        WriteDrawLine("replace-topology-mismatch\n");
        return false;
    }
    ID3D11RasterizerState* rasterizer = nullptr;
    context->RSGetState(&rasterizer);
    bool scissor_enable = false;
    if (rasterizer != nullptr) {
        D3D11_RASTERIZER_DESC desc{};
        rasterizer->GetDesc(&desc);
        scissor_enable = desc.ScissorEnable != FALSE;
        rasterizer->Release();
    }
    if (scissor_enable != state.scissor_enable) {
        WriteDrawLine("replace-scissor-mismatch\n");
        return false;
    }
    if (scissor_enable) {
        UINT scissor_count = 1;
        D3D11_RECT scissor_rect{};
        context->RSGetScissorRects(&scissor_count, &scissor_rect);
        if (scissor_count != 1 ||
            scissor_rect.left != state.scissor_left ||
            scissor_rect.top != state.scissor_top ||
            scissor_rect.right != state.scissor_right ||
            scissor_rect.bottom != state.scissor_bottom) {
            WriteDrawLine("replace-scissor-mismatch\n");
            return false;
        }
    }
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    context->VSGetShader(&vs, nullptr, nullptr);
    context->PSGetShader(&ps, nullptr, nullptr);
    const uint64_t vs_hash = LookupShaderHash(vs, true);
    const uint64_t ps_hash = LookupShaderHash(ps, false);
    if (vs != nullptr) vs->Release();
    if (ps != nullptr) ps->Release();
    if (vs_hash == 0 || ps_hash == 0) {
        WriteDrawLine("replace-hash-missing\n");
        return false;
    }
    if (vs_hash != state.vs_hash || ps_hash != state.ps_hash) {
        WriteDrawLine("replace-hash-mismatch\n");
        return false;
    }
    return true;
}

inline bool LiveRenderEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderControlEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_CONTROL", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderSharedEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_SHARED", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderValidationRequested() {
    wchar_t text[8] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderExternalRequested() {
    wchar_t text[8] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_EXTERNAL", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderPostDrawEnabled() {
    wchar_t text[8] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_POSTDRAW", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderPostDrawWrongEnabled() {
    wchar_t text[8] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_POSTDRAW_WRONG", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderPostDrawPoisonEnabled() {
    wchar_t text[8] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_POSTDRAW_POISON", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderPostDrawCaptureRequested() {
    wchar_t text[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE", text, MAX_PATH);
    return length > 0 && length < MAX_PATH;
}

inline bool LiveRenderLiveBeforeEnabled() {
    wchar_t text[8] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_LIVE_BEFORE", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderFrameLogEnabled() {
    wchar_t text[8] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_FRAME_LOG", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderLiveDepthPreflightEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderLiveResourcesEnabled() {
    wchar_t text[8] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_LIVE_RESOURCES", text, 8);
    return length == 1 && text[0] == L'1';
}

// Opt-in ABI 8 live depth bundle. Off by default: the captured-reference flag
// can reject live CB values that differ from the capture, so the accepted ABI 7
// captured-geometry path remains the default.
inline bool LiveRenderLiveDepthResourcesEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES", text, 8);
    return length == 1 && text[0] == L'1';
}

// Test-only live reference gate: compare the live-bundle render with a shared
// copy of the real post-draw RTV on the GPU.
inline bool LiveRenderDepthReferenceEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_DEPTH_REFERENCE", text, 8);
    return length == 1 && text[0] == L'1';
}

// Test-only second-title preflight: resolve a live 4x MSAA sRGB RTV into a
// shareable non-MSAA texture. This proves the Aperture target path without
// claiming a sprite replacement.
inline bool LiveRenderAperturePreflightEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_APERTURE_PREFLIGHT", text, 8);
    return length == 1 && text[0] == L'1';
}

inline bool LiveRenderApertureSpriteEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_APERTURE_SPRITE", text, 8);
    return length == 1 && text[0] == L'1';
}

// Opt-in: match the Aperture sprite by its within-frame draw ordinal instead of
// the process-global ordinal, so the replacement runs once per frame. The
// captured sprite draw is the first draw of each frame in the observed title;
// the shader/argument checks still gate every match.
inline bool LiveRenderApertureSpritePerFrameEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME", text, 8);
    return length == 1 && text[0] == L'1';
}

// Test-only overwrite proof: clear the live MSAA target to magenta after the
// pre-draw match, then blit the sprite. A post-blit resolve that matches the
// sprite checksum can only happen if the blit actually wrote the target.
inline bool LiveRenderApertureSpritePoisonEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_APERTURE_SPRITE_POISON", text, 8);
    return length == 1 && text[0] == L'1';
}

// Test-only control: flips the high byte of the first packed index so the GPU
// checksum must mismatch. It proves the packed live bytes feed the replay.
inline bool LiveRenderLiveResourcesPoisonEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_LIVE_RESOURCES_POISON", text, 8);
    return length == 1 && text[0] == L'1';
}

// Test-only control: packs the same live state twice so the second call must
// exercise the cache-hit path before the helper runs.
inline bool LiveRenderLiveResourcesCacheSelfTestEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_LIVE_RESOURCES_CACHE_SELFTEST", text, 8);
    return length == 1 && text[0] == L'1';
}

// Test-only control: poison only the second (cache-hit) pack so a skipped
// refresh would leave the first pack's unpoisoned texture and reveal itself.
inline bool LiveRenderLiveResourcesCacheSelfTestPoisonSecondEnabled() {
    wchar_t text[8] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_LIVE_RESOURCES_CACHE_SELFTEST_POISON_SECOND", text, 8);
    return length == 1 && text[0] == L'1';
}

inline uint32_t AlignLiveResourceSize(uint32_t size) {
    return (size + 255u) & ~255u;
}

inline uint64_t AlignLiveResourceSize64(uint64_t size) {
    return (size + 255ull) & ~255ull;
}

struct LiveDepthBundleLayout {
    uint32_t vb_offset[3] = {};
    uint32_t vb_size[3] = {};
    uint32_t ib_offset = 0;
    uint32_t ib_size = 0;
    uint32_t cb_offset[4] = {};
    uint32_t cb_size[4] = {};
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t packed_size = 0;
    uint32_t dispatch_groups = 0;
};

// Depth-background layout: three vertex streams, one index buffer and four VS
// constant buffers. The same 64-bit limits as the single-stream layout apply.
inline bool ComputeLiveDepthBundleLayout(const uint32_t vb_sizes[3],
                                         uint32_t ib_size,
                                         const uint32_t cb_sizes[4],
                                         LiveDepthBundleLayout* out) {
    if (vb_sizes == nullptr || cb_sizes == nullptr || out == nullptr) return false;
    uint64_t offset = 0;
    LiveDepthBundleLayout layout;
    for (uint32_t i = 0; i < 3; ++i) {
        layout.vb_offset[i] = static_cast<uint32_t>(offset);
        layout.vb_size[i] = vb_sizes[i];
        offset = AlignLiveResourceSize64(offset + vb_sizes[i]);
    }
    layout.ib_offset = static_cast<uint32_t>(offset);
    layout.ib_size = ib_size;
    offset = AlignLiveResourceSize64(offset + ib_size);
    for (uint32_t i = 0; i < 4; ++i) {
        layout.cb_offset[i] = static_cast<uint32_t>(offset);
        layout.cb_size[i] = cb_sizes[i];
        offset = AlignLiveResourceSize64(offset + cb_sizes[i]);
    }
    const uint64_t bundle_size = AlignLiveResourceSize64(offset);
    if (bundle_size == 0 || bundle_size > UINT32_MAX) return false;
    const uint64_t width =
        (std::min)(bundle_size, static_cast<uint64_t>(16384));
    const uint64_t height = (bundle_size + width - 1) / width;
    const uint64_t texel_count = width * height;
    const uint64_t packed_size = (texel_count + 3ull) & ~3ull;
    const uint64_t groups = (texel_count + 255ull) / 256ull;
    if (height > 16384 || texel_count > UINT32_MAX ||
        packed_size > UINT32_MAX ||
        groups > D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION) {
        return false;
    }
    layout.width = static_cast<uint32_t>(width);
    layout.height = static_cast<uint32_t>(height);
    layout.packed_size = static_cast<uint32_t>(packed_size);
    layout.dispatch_groups = static_cast<uint32_t>(groups);
    *out = layout;
    return true;
}

struct LiveBundleLayout {
    uint32_t vb_offset = 0;
    uint32_t ib_offset = 0;
    uint32_t cb0_offset = 0;
    uint32_t cb1_offset = 0;
    uint32_t cb2_offset = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t packed_size = 0;
    uint32_t dispatch_groups = 0;
};

// Pure layout/bounds check so the dispatch and texture limits can be tested
// without a D3D11 device.
inline bool ComputeLiveBundleLayout(uint32_t vb_size, uint32_t ib_size,
                                    uint32_t cb0_size, uint32_t cb1_size,
                                    uint32_t cb2_size, LiveBundleLayout* out) {
    if (out == nullptr) return false;
    const uint64_t vb_offset = 0;
    const uint64_t ib_offset = AlignLiveResourceSize64(vb_offset + vb_size);
    const uint64_t cb0_offset = AlignLiveResourceSize64(ib_offset + ib_size);
    const uint64_t cb1_offset = AlignLiveResourceSize64(cb0_offset + cb0_size);
    const uint64_t cb2_offset = AlignLiveResourceSize64(cb1_offset + cb1_size);
    const uint64_t bundle_size = AlignLiveResourceSize64(cb2_offset + cb2_size);
    if (bundle_size == 0 || bundle_size > UINT32_MAX) return false;
    const uint64_t width = (std::min)(bundle_size, static_cast<uint64_t>(16384));
    const uint64_t height = (bundle_size + width - 1) / width;
    const uint64_t texel_count = width * height;
    const uint64_t packed_size = (texel_count + 3ull) & ~3ull;
    const uint64_t groups = (texel_count + 255ull) / 256ull;
    if (height > 16384 || texel_count > UINT32_MAX ||
        packed_size > UINT32_MAX ||
        groups > D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION) {
        return false;
    }
    out->vb_offset = static_cast<uint32_t>(vb_offset);
    out->ib_offset = static_cast<uint32_t>(ib_offset);
    out->cb0_offset = static_cast<uint32_t>(cb0_offset);
    out->cb1_offset = static_cast<uint32_t>(cb1_offset);
    out->cb2_offset = static_cast<uint32_t>(cb2_offset);
    out->width = static_cast<uint32_t>(width);
    out->height = static_cast<uint32_t>(height);
    out->packed_size = static_cast<uint32_t>(packed_size);
    out->dispatch_groups = static_cast<uint32_t>(groups);
    return true;
}

// External mode requires the ABI 3+ evidence exports at load.
// A stale ABI 3 DLL without them must not reach either the shared or pixel path.
inline bool ExternalLiveAbiSupported(unsigned abi_version,
                                    bool has_translator,
                                    bool has_validation,
                                    bool has_validation_errors) {
    return abi_version >= 3 && has_translator && has_validation &&
           has_validation_errors;
}

struct LiveRendererState {
    std::mutex mutex;
    bool attempted = false;
    bool ready = false;
    HMODULE module = nullptr;
    using RenderFn = int (*)(const char*, unsigned char*, size_t, size_t*, char*, size_t);
    using SharedFn = int (*)(const char*, void*, unsigned, unsigned, unsigned,
                             unsigned long long, int, int, unsigned long long*, char*,
                             size_t);
    using SharedGpuFn = int (*)(const char*, void*, unsigned, unsigned, unsigned,
                                unsigned long long, int, int, unsigned*, char*, size_t);
    using SharedFlaggedFn = int (*)(const char*, void*, void*, unsigned, unsigned,
                                    unsigned, unsigned long long, int, int,
                                    const unsigned*, char*, size_t);
    using SharedFlaggedLiveBeforeFn = int (*)(const char*, void*, void*, void*,
                                              unsigned, unsigned, unsigned,
                                              unsigned long long, int, int,
                                              const unsigned*, char*, size_t);
    using SharedFlaggedLiveResourcesFn =
        int (*)(const char*, void*, void*, void*, void*, unsigned, unsigned,
                unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                unsigned, unsigned long long, int, int, const unsigned*, char*,
                size_t);
    using SharedFlaggedLiveDepthFn =
        int (*)(const char*, void*, void*, void*, void*, unsigned, unsigned,
                unsigned, unsigned long long, int, const unsigned*, char*,
                size_t);
    using SharedFlaggedLiveDepthResourcesFn =
        int (*)(const char*, void*, void*, void*, void*, void*, unsigned,
                unsigned, const unsigned*, const unsigned*, const unsigned*,
                unsigned, unsigned, const unsigned*, const unsigned*, unsigned,
                unsigned, unsigned, unsigned long long, int, const unsigned*,
                char*, size_t);
    using SharedFlaggedLiveDepthReferenceFn =
        int (*)(const char*, void*, void*, void*, void*, void*, void*, unsigned,
                unsigned, const unsigned*, const unsigned*, const unsigned*,
                unsigned, unsigned, const unsigned*, const unsigned*, unsigned,
                unsigned, unsigned, unsigned long long, int, char*, size_t);
    using ProbeDepthKmtFn = int (*)(void*, unsigned, unsigned,
                                    unsigned long long, int, char*, size_t);
    using ProbeColorKmtFn = int (*)(void*, unsigned, unsigned, unsigned,
                                    unsigned long long, int, unsigned*, char*,
                                    size_t);
    using VersionFn = unsigned (*)();
    using ValidationFn = int (*)();
    using ValidationErrorsFn = unsigned (*)();
    using TranslatorFn = const char* (*)();
    using BackendPathFn = const char* (*)();
    using DenormFn = int (*)();
    RenderFn render = nullptr;
    SharedFn shared = nullptr;
    SharedGpuFn shared_gpu = nullptr;
    SharedFlaggedFn shared_flagged = nullptr;
    SharedFlaggedLiveBeforeFn shared_flagged_live_before = nullptr;
    SharedFlaggedLiveResourcesFn shared_flagged_live_resources = nullptr;
    SharedFlaggedLiveDepthFn shared_flagged_live_depth = nullptr;
    SharedFlaggedLiveDepthResourcesFn shared_flagged_live_depth_resources = nullptr;
    SharedFlaggedLiveDepthReferenceFn shared_flagged_live_depth_reference = nullptr;
    ProbeDepthKmtFn probe_depth_kmt = nullptr;
    ProbeColorKmtFn probe_color_kmt = nullptr;
    using ApertureSpriteFn = int (*)(const char*, void*, unsigned, unsigned,
                                     unsigned, unsigned long long, int, unsigned*,
                                     char*, size_t);
    ApertureSpriteFn aperture_sprite_to_kmt = nullptr;
    VersionFn version = nullptr;
    ValidationFn validation = nullptr;
    ValidationErrorsFn validation_errors = nullptr;
    TranslatorFn translator = nullptr;
    BackendPathFn backend_path = nullptr;
    DenormFn denorm = nullptr;
    unsigned abi_version = 0;
};

inline LiveRendererState& LiveRenderer() {
    static LiveRendererState state;
    return state;
}

inline uint64_t Fnv1a(const uint8_t* data, size_t size) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

inline bool EnsureLiveRendererLoaded(LiveRendererState& live, std::string* error) {
    if (live.attempted) return live.ready;
    live.attempted = true;
    wchar_t path[MAX_PATH] = {};
    DWORD length = GetEnvironmentVariableW(L"VULTRA_LIVE_RENDERER", path, MAX_PATH);
    if (length >= MAX_PATH) {
        WriteDrawLine("live-render-path-too-long\n");
        if (error) *error = "VULTRA_LIVE_RENDERER is too long";
        return false;
    }
    if (length == 0) {
        HMODULE self = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&EnsureLiveRendererLoaded), &self)) {
            if (GetModuleFileNameW(self, path, MAX_PATH) > 0) {
                std::wstring module_path(path);
                const auto slash = module_path.find_last_of(L"\\/");
                module_path =
                    slash == std::wstring::npos ? std::wstring() : module_path.substr(0, slash + 1);
                module_path += L"vultra_live_render.dll";
                length = static_cast<DWORD>(module_path.size());
                if (length < MAX_PATH) {
                    wcsncpy_s(path, module_path.c_str(), _TRUNCATE);
                }
            }
        }
    }
    if (length == 0 || length >= MAX_PATH) {
        WriteDrawLine("live-render-path-missing\n");
        if (error) *error = "VULTRA_LIVE_RENDERER is not set";
        return false;
    }
    const bool absolute_path =
        (length >= 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) ||
        (length >= 2 && path[0] == L'\\' && path[1] == L'\\');
    if (!absolute_path) {
        WriteDrawLine("live-render-path-not-absolute\n");
        if (error) *error = "VULTRA_LIVE_RENDERER must be an absolute path";
        return false;
    }
    std::wstring file_name(path);
    const auto separator = file_name.find_last_of(L"\\/");
    if (separator != std::wstring::npos) file_name.erase(0, separator + 1);
    if (_wcsicmp(file_name.c_str(), L"vultra_live_render.dll") != 0) {
        WriteDrawLine("live-render-path-rejected\n");
        if (error) *error = "VULTRA_LIVE_RENDERER must name vultra_live_render.dll";
        return false;
    }
    live.module = LoadLibraryW(path);
    if (live.module == nullptr) {
        WriteDrawLine("live-render-load-failed\n");
        if (error) *error = "LoadLibraryW(vultra_live_render.dll) failed";
        return false;
    }
    live.render = reinterpret_cast<LiveRendererState::RenderFn>(
        GetProcAddress(live.module, "VultraLiveRender"));
    if (live.render == nullptr) {
        WriteDrawLine("live-render-export-missing\n");
        if (error) *error = "VultraLiveRender export is missing";
        return false;
    }
    live.version = reinterpret_cast<LiveRendererState::VersionFn>(
        GetProcAddress(live.module, "VultraLiveRenderAbiVersion"));
    if (live.version == nullptr) {
        WriteDrawLine("live-render-abi-mismatch\n");
        if (error) *error = "VultraLiveRender ABI version is missing";
        return false;
    }
    live.abi_version = live.version();
    if (live.abi_version == 0 || live.abi_version > 10) {
        WriteDrawLine("live-render-abi-mismatch\n");
        if (error) *error = "VultraLiveRender ABI version is unsupported";
        return false;
    }
    // The helper stays loaded until process exit. After the first render it may
    // own Vulkan state and callbacks that cannot be safely torn down by
    // FreeLibrary while the game is still running. Initialization failure is
    // sticky for the same reason.
    WriteDrawLine("live-render-module-retained\n");
    live.ready = true;
    live.shared = reinterpret_cast<LiveRendererState::SharedFn>(
        GetProcAddress(live.module, "VultraLiveRenderShared"));
    live.shared_gpu = reinterpret_cast<LiveRendererState::SharedGpuFn>(
        GetProcAddress(live.module, "VultraLiveRenderSharedGpu"));
    live.shared_flagged = reinterpret_cast<LiveRendererState::SharedFlaggedFn>(
        GetProcAddress(live.module, "VultraLiveRenderSharedFlagged"));
    live.shared_flagged_live_before =
        reinterpret_cast<LiveRendererState::SharedFlaggedLiveBeforeFn>(
            GetProcAddress(live.module, "VultraLiveRenderSharedFlaggedLiveBefore"));
    live.shared_flagged_live_resources =
        reinterpret_cast<LiveRendererState::SharedFlaggedLiveResourcesFn>(
            GetProcAddress(live.module,
                           "VultraLiveRenderSharedFlaggedLiveResources"));
    live.shared_flagged_live_depth =
        reinterpret_cast<LiveRendererState::SharedFlaggedLiveDepthFn>(
            GetProcAddress(live.module,
                           "VultraLiveRenderSharedFlaggedLiveDepth"));
    live.shared_flagged_live_depth_resources =
        reinterpret_cast<LiveRendererState::SharedFlaggedLiveDepthResourcesFn>(
            GetProcAddress(live.module,
                           "VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided"));
    live.shared_flagged_live_depth_reference =
        reinterpret_cast<LiveRendererState::SharedFlaggedLiveDepthReferenceFn>(
            GetProcAddress(live.module,
                           "VultraLiveRenderSharedFlaggedLiveDepthReference"));
    live.probe_depth_kmt = reinterpret_cast<LiveRendererState::ProbeDepthKmtFn>(
        GetProcAddress(live.module, "VultraLiveRenderProbeDepthKmt"));
    live.probe_color_kmt = reinterpret_cast<LiveRendererState::ProbeColorKmtFn>(
        GetProcAddress(live.module, "VultraLiveRenderProbeColorKmt"));
    live.aperture_sprite_to_kmt =
        reinterpret_cast<LiveRendererState::ApertureSpriteFn>(
            GetProcAddress(live.module,
                           "VultraLiveRenderApertureSpriteToKmt"));
    live.validation = reinterpret_cast<LiveRendererState::ValidationFn>(
        GetProcAddress(live.module, "VultraLiveRenderLastValidationEnabled"));
    live.validation_errors = reinterpret_cast<LiveRendererState::ValidationErrorsFn>(
        GetProcAddress(live.module, "VultraLiveRenderLastValidationErrorCount"));
    live.translator = reinterpret_cast<LiveRendererState::TranslatorFn>(
        GetProcAddress(live.module, "VultraLiveRenderLastTranslator"));
    live.backend_path = reinterpret_cast<LiveRendererState::BackendPathFn>(
        GetProcAddress(live.module, "VultraLiveRenderLastBackendPath"));
    live.denorm = reinterpret_cast<LiveRendererState::DenormFn>(
        GetProcAddress(live.module, "VultraLiveRenderLastDenormFallback"));
    if (LiveRenderExternalRequested() &&
        !ExternalLiveAbiSupported(live.abi_version, live.translator != nullptr,
                                  live.validation != nullptr,
                                  live.validation_errors != nullptr)) {
        WriteDrawLine("live-render-external-exports-missing\n");
        if (error) {
            *error =
                "external live renderer requires ABI 3 translator/validation exports";
        }
        live.ready = false;
        return false;
    }
    char abi_line[64] = {};
    std::snprintf(abi_line, sizeof(abi_line), "live-render-abi=%u\n", live.abi_version);
    WriteDrawLine(abi_line);
    return true;
}

inline bool VerifyExternalLiveRender(const LiveRendererState& live,
                                     std::string* error) {
    if (!LiveRenderExternalRequested()) return true;
    const char* translator =
        live.translator != nullptr ? live.translator() : nullptr;
    const bool translator_ok =
        translator != nullptr && _stricmp(translator, "external-backend") == 0;
    const bool validation_enabled =
        live.validation != nullptr && live.validation() != 0;
    const bool validation_ok =
        !LiveRenderValidationRequested() ||
        (validation_enabled && live.validation_errors != nullptr &&
         live.validation_errors() == 0);
    if (!translator_ok || !validation_ok) {
        WriteDrawLine("live-render-external-unverified\n");
        if (error) {
            *error = "external live renderer did not prove external shader use";
        }
        return false;
    }
    WriteDrawLine("live-render-external=verified\n");
    return true;
}

inline bool RenderLiveDraw(ReplacementCapture* state, std::vector<uint8_t>* pixels,
                           std::string* error) {
    if (state == nullptr || pixels == nullptr) return false;
    LiveRendererState& live = LiveRenderer();
    std::lock_guard<std::mutex> lock(live.mutex);
    if (!EnsureLiveRendererLoaded(live, error)) return false;
    if (live.render == nullptr) return false;
    const size_t expected = static_cast<size_t>(state->width) * state->height * 4;
    pixels->resize(expected);
    size_t written = 0;
    char message[512] = {};
    const int ok = live.render(state->directory.c_str(), pixels->data(), pixels->size(),
                               &written, message, sizeof(message));
    if (ok == 0 || written != expected) {
        WriteDrawLine("live-render-failed\n");
        if (error) *error = message[0] != '\0' ? message : "live Vulkan render failed";
        return false;
    }
    if (!VerifyExternalLiveRender(live, error)) return false;
    pixels->resize(written);
    const uint64_t hash = Fnv1a(pixels->data(), pixels->size());
    char line[128] = {};
    std::snprintf(line, sizeof(line), "live-render-checksum=0x%016llx size=%llu\n",
                  static_cast<unsigned long long>(hash),
                  static_cast<unsigned long long>(pixels->size()));
    WriteDrawLine(line);
    const bool control = LiveRenderControlEnabled();
    if (!control && hash != state->expected_checksum) {
        WriteDrawLine("live-render-mismatch\n");
        if (error) *error = "live Vulkan output does not match the captured RTV";
        return false;
    }
    WriteDrawLine(control ? "live-render-status=control\n" : "live-render-status=ok\n");
    return true;
}

enum class SharedLiveResult { Failed, Uploaded, Unverified };

inline SharedLiveResult RenderLiveDrawShared(ReplacementCapture* state,
                                             ID3D11Device* device,
                                             ID3D11Texture2D* target,
                                             ID3D11DeviceContext* context,
                                             std::string* error) {
    if (state == nullptr || device == nullptr || target == nullptr || context == nullptr) {
        return SharedLiveResult::Failed;
    }
    LiveRendererState& live = LiveRenderer();
    std::lock_guard<std::mutex> lock(live.mutex);
    if (!EnsureLiveRendererLoaded(live, error)) return SharedLiveResult::Failed;
    if (live.shared == nullptr || live.abi_version < 2) {
        WriteDrawLine("live-render-shared-export-missing\n");
        if (error) *error = "shared live-render export is unavailable";
        return SharedLiveResult::Failed;
    }
    D3D11_TEXTURE2D_DESC desc{};
    target->GetDesc(&desc);
    const auto target_format = desc.Format;
    const bool format_ok =
        target_format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
        target_format == DXGI_FORMAT_R8G8B8A8_UNORM ||
        target_format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    if (!format_ok || desc.Width != state->width || desc.Height != state->height ||
        desc.SampleDesc.Count != 1) {
        char line[160] = {};
        std::snprintf(line, sizeof(line),
                      "live-render-shared-target format=%u size=%ux%u samples=%u state=%u/%ux%u\n",
                      static_cast<unsigned>(desc.Format), desc.Width, desc.Height,
                      desc.SampleDesc.Count, state->format, state->width, state->height);
        WriteDrawLine(line);
        WriteDrawLine("live-render-shared-target-unsupported\n");
        WriteDrawLine("live-render-shared-status=failed\n");
        if (error) *error = "the game target is not a compatible shared-texture target";
        return SharedLiveResult::Failed;
    }
    D3D11_TEXTURE2D_DESC shared_desc = desc;
    shared_desc.Format = target_format;
    shared_desc.MipLevels = 1;
    shared_desc.ArraySize = 1;
    shared_desc.Usage = D3D11_USAGE_DEFAULT;
    shared_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    shared_desc.CPUAccessFlags = 0;
    shared_desc.MiscFlags =
        D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ID3D11Texture2D* shared_texture = nullptr;
    if (FAILED(device->CreateTexture2D(&shared_desc, nullptr, &shared_texture)) ||
        shared_texture == nullptr) {
        WriteDrawLine("live-render-shared-create-failed\n");
        WriteDrawLine("live-render-shared-status=failed\n");
        if (error) *error = "CreateTexture2D (shared live target) failed";
        return SharedLiveResult::Failed;
    }
    IDXGIResource1* resource = nullptr;
    HANDLE shared_handle = nullptr;
    IDXGIDevice* dxgi_device = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIKeyedMutex* mutex = nullptr;
    bool mutex_acquired = false;
    bool ok = SUCCEEDED(shared_texture->QueryInterface(IID_PPV_ARGS(&resource))) &&
              resource != nullptr;
    if (ok) {
        ok = SUCCEEDED(resource->CreateSharedHandle(
                  nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                  nullptr, &shared_handle)) &&
              shared_handle != nullptr;
    }
    uint64_t luid = 0;
    if (ok) {
        ok = SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device))) &&
             dxgi_device != nullptr &&
             SUCCEEDED(dxgi_device->GetAdapter(&adapter)) && adapter != nullptr;
        if (ok) {
            DXGI_ADAPTER_DESC adapter_desc{};
            ok = SUCCEEDED(adapter->GetDesc(&adapter_desc));
            if (ok) {
                std::memcpy(&luid, &adapter_desc.AdapterLuid, sizeof(luid));
            }
        }
    }
    const bool control = LiveRenderControlEnabled();
    bool helper_ok = false;
    bool checksum_mismatch = false;
    uint64_t hash = 0;
    GpuChecksum gpu_checksum;
    char message[512] = {};
    const ULONGLONG helper_start_ms = GetTickCount64();
    if (ok && live.shared_gpu != nullptr && live.abi_version >= 3) {
        if (live.shared_gpu(state->directory.c_str(), shared_handle, state->width,
                            state->height, state->format, luid, 1, 1,
                            gpu_checksum.values, message, sizeof(message)) != 0) {
            helper_ok = true;
            WriteDrawLine("live-render-shared-mode=gpu-checksum\n");
            char line[192] = {};
            std::snprintf(line, sizeof(line),
                          "live-render-shared-gpu-checksum=%08x%08x%08x%08x\n",
                          gpu_checksum.values[0], gpu_checksum.values[1],
                          gpu_checksum.values[2], gpu_checksum.values[3]);
            WriteDrawLine(line);
            if (!control && gpu_checksum != state->expected_gpu_checksum) {
                WriteDrawLine("live-render-shared-mismatch\n");
                WriteDrawLine("live-render-shared-status=mismatch\n");
                checksum_mismatch = true;
                if (error) *error = "shared GPU checksum does not match the captured RTV";
                ok = false;
            }
        } else {
            WriteDrawLine("live-render-shared-gpu-failed\n");
            if (message[0] != '\0') {
                std::string error_line = "live-render-shared-gpu-error=";
                error_line += message;
                error_line += "\n";
                WriteDrawLine(error_line.c_str());
            }
        }
    }
    if (ok && !helper_ok && LiveRenderExternalRequested()) {
        WriteDrawLine("live-render-shared-external-unverified\n");
        if (error) {
            *error = "external live renderer did not prove external shader use";
        }
        ok = false;
    }
    if (ok && !helper_ok && live.shared != nullptr) {
        if (live.shared(state->directory.c_str(), shared_handle, state->width,
                        state->height, state->format, luid, 1, 1, &hash, message,
                        sizeof(message)) != 0) {
            helper_ok = true;
            WriteDrawLine("live-render-shared-mode=cpu-checksum\n");
            char line[128] = {};
            std::snprintf(line, sizeof(line),
                          "live-render-shared-checksum=0x%016llx size=%llu\n",
                          static_cast<unsigned long long>(hash),
                          static_cast<unsigned long long>(
                              static_cast<size_t>(state->width) * state->height * 4));
            WriteDrawLine(line);
            if (!control && hash != state->expected_checksum) {
                WriteDrawLine("live-render-shared-mismatch\n");
                WriteDrawLine("live-render-shared-status=mismatch\n");
                checksum_mismatch = true;
                if (error) *error = "shared Vulkan output does not match the captured RTV";
                ok = false;
            }
        } else {
            WriteDrawLine("live-render-shared-failed\n");
            if (message[0] != '\0') {
                std::string error_line = "live-render-shared-error=";
                error_line += message;
                error_line += "\n";
                WriteDrawLine(error_line.c_str());
            }
            if (error) *error = message[0] != '\0' ? message : "shared live render failed";
            ok = false;
        }
    }
    if (!helper_ok) ok = false;
    if (checksum_mismatch) ok = false;
    if (helper_ok) {
        char timing_line[96] = {};
        std::snprintf(timing_line, sizeof(timing_line),
                      "live-render-shared-helper-ms=%llu\n",
                      static_cast<unsigned long long>(GetTickCount64() -
                                                      helper_start_ms));
        WriteDrawLine(timing_line);
        if (live.validation != nullptr) {
            const bool validation_enabled = live.validation() != 0;
            const bool validation_requested = LiveRenderValidationRequested();
            if (validation_enabled) {
                WriteDrawLine("live-render-shared-validation=enabled\n");
            } else if (validation_requested) {
                WriteDrawLine("live-render-shared-validation=requested-unavailable\n");
            } else {
                WriteDrawLine("live-render-shared-validation=disabled\n");
            }
        }
        if (live.validation_errors != nullptr) {
            const bool validation_enabled =
                live.validation != nullptr && live.validation() != 0;
            char errors_line[96] = {};
            if (validation_enabled) {
                std::snprintf(errors_line, sizeof(errors_line),
                              "live-render-shared-validation-errors=%u\n",
                              live.validation_errors());
            } else {
                std::snprintf(errors_line, sizeof(errors_line),
                              "live-render-shared-validation-errors=disabled\n");
            }
            WriteDrawLine(errors_line);
        }
        if (live.translator != nullptr) {
            const char* translator = live.translator();
            if (translator != nullptr && translator[0] != '\0') {
                std::string line = "live-render-shared-translator=";
                line += translator;
                line += "\n";
                WriteDrawLine(line.c_str());
            }
        }
        if (live.backend_path != nullptr) {
            const char* backend = live.backend_path();
            if (backend != nullptr && backend[0] != '\0') {
                std::string line = "live-render-shared-backend=";
                line += backend;
                line += "\n";
                WriteDrawLine(line.c_str());
            }
        }
        if (live.denorm != nullptr) {
            char denorm_line[96] = {};
            std::snprintf(denorm_line, sizeof(denorm_line),
                          "live-render-shared-denorm-fallback=%d\n",
                          live.denorm() != 0 ? 1 : 0);
            WriteDrawLine(denorm_line);
        }
        if (LiveRenderExternalRequested()) {
            const char* translator =
                live.translator != nullptr ? live.translator() : nullptr;
            const bool translator_ok =
                translator != nullptr &&
                _stricmp(translator, "external-backend") == 0;
            const bool validation_ok =
                !LiveRenderValidationRequested() ||
                (live.validation != nullptr && live.validation() != 0 &&
                 live.validation_errors != nullptr &&
                 live.validation_errors() == 0);
            if (!translator_ok || !validation_ok) {
                WriteDrawLine("live-render-shared-external-unverified\n");
                if (error) {
                    *error = "external live renderer did not prove external shader use";
                }
                ok = false;
                helper_ok = false;
            } else {
                WriteDrawLine("live-render-shared-external=verified\n");
            }
        }
    } else if (live.validation != nullptr) {
        WriteDrawLine("live-render-shared-validation=unavailable\n");
    }
    if (ok) {
        ok = SUCCEEDED(shared_texture->QueryInterface(IID_PPV_ARGS(&mutex))) &&
             mutex != nullptr;
        if (ok) {
            const HRESULT acquire = mutex->AcquireSync(1, 5000);
            if (acquire == S_OK) {
                mutex_acquired = true;
            } else if (acquire == WAIT_ABANDONED) {
                // Ownership is granted, but the previous owner did not release.
                mutex_acquired = true;
                WriteDrawLine("live-render-shared-mutex-abandoned\n");
            } else {
                ok = false;
                char line[96] = {};
                std::snprintf(line, sizeof(line),
                              "live-render-shared-mutex-failed=0x%08X\n",
                              static_cast<unsigned>(acquire));
                WriteDrawLine(line);
                if (error) *error = "IDXGIKeyedMutex acquire failed";
            }
        } else {
            WriteDrawLine("live-render-shared-mutex-query-failed\n");
            if (error) *error = "IDXGIKeyedMutex query failed";
        }
    }
    // Create the completion query before the copy. If query creation fails, the
    // target has not been modified and the normal fallback path is safe.
    D3D11_QUERY_DESC query_desc{};
    query_desc.Query = D3D11_QUERY_EVENT;
    ID3D11Query* query = nullptr;
    if (ok) {
        ok = SUCCEEDED(device->CreateQuery(&query_desc, &query)) && query != nullptr;
        if (!ok) {
            WriteDrawLine("live-render-shared-query-failed\n");
            if (error) *error = "D3D11 event query creation failed";
        }
    }
    bool copy_issued = false;
    bool copy_confirmed = false;
    if (ok) {
        context->CopyResource(target, shared_texture);
        copy_issued = true;
        context->Flush();
        context->End(query);
        HRESULT query_result = S_FALSE;
        for (int i = 0; i < 5000 && query_result == S_FALSE; ++i) {
            query_result = context->GetData(query, nullptr, 0, 0);
            if (query_result == S_FALSE) Sleep(1);
        }
        copy_confirmed = query_result == S_OK;
    }
    if (query != nullptr) query->Release();
    if (mutex_acquired) {
        // A release failure does not invalidate the already-confirmed copy, but
        // it leaves the key state uncertain; record it and keep the success
        // status tied to the copy.
        if (FAILED(mutex->ReleaseSync(0))) {
            WriteDrawLine("live-render-shared-release-failed\n");
        }
    }
    if (mutex != nullptr) mutex->Release();
    if (adapter != nullptr) adapter->Release();
    if (dxgi_device != nullptr) dxgi_device->Release();
    if (resource != nullptr) resource->Release();
    if (shared_handle != nullptr) CloseHandle(shared_handle);
    if (shared_texture != nullptr) shared_texture->Release();
    const bool device_ok = device->GetDeviceRemovedReason() == S_OK;
    if (copy_confirmed && device_ok) {
        char line[128] = {};
        std::snprintf(line, sizeof(line),
                      "live-render-shared-status=%s luid=%016llx keyed_mutex=used\n",
                      control ? "control" : "ok",
                      static_cast<unsigned long long>(luid));
        WriteDrawLine(line);
        return SharedLiveResult::Uploaded;
    }
    if (copy_issued) {
        WriteDrawLine("live-render-shared-status=unverified\n");
        if (error) *error = "shared texture copy was issued but not confirmed";
        return SharedLiveResult::Unverified;
    }
    if (!checksum_mismatch) {
        WriteDrawLine("live-render-shared-status=failed\n");
    }
    return SharedLiveResult::Failed;
}

using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR,
                                      const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR,
                                      LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

inline D3DCompileFn LoadD3DCompile() {
    static D3DCompileFn compile = []() -> D3DCompileFn {
        wchar_t system_dir[MAX_PATH] = {};
        if (GetSystemDirectoryW(system_dir, MAX_PATH) == 0) return nullptr;
        std::wstring path(system_dir);
        path += L"\\d3dcompiler_47.dll";
        HMODULE module = LoadLibraryW(path.c_str());
        if (module == nullptr) return nullptr;
        return reinterpret_cast<D3DCompileFn>(
            GetProcAddress(module, "D3DCompile"));
    }();
    return compile;
}

inline bool CompilePostDrawShader(const char* entry, const char* target,
                                  ID3DBlob** blob) {
    static const char* kSource = R"(
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 p = float2(id == 2 ? 3.0 : -1.0, id == 1 ? 3.0 : -1.0);
    o.pos = float4(p, 0.0, 1.0);
    o.uv = float2((p.x + 1.0) * 0.5, 1.0 - (p.y + 1.0) * 0.5);
    return o;
}
Texture2D<float4> Color : register(t0);
Texture2D<uint> Flag : register(t1);
SamplerState LinearSampler : register(s0);
float4 PSMain(VSOut i) : SV_Target {
    if (Flag.Load(int3(0, 0, 0)).r == 0u) discard;
    return Color.Sample(LinearSampler, i.uv);
}
)";
    const D3DCompileFn compile = LoadD3DCompile();
    if (compile == nullptr) return false;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(kSource, std::strlen(kSource), "vultra_postdraw",
                               nullptr, nullptr, entry, target,
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &errors);
    if (errors != nullptr) errors->Release();
    return SUCCEEDED(hr) && blob != nullptr && *blob != nullptr;
}

inline bool WaitForD3D11Queue(ID3D11DeviceContext* context);

inline bool CompileLivePackShader(ID3DBlob** blob) {
    static const char* kSource = R"(
ByteAddressBuffer PackSource : register(t0);
RWTexture2D<uint> PackDest : register(u0);
cbuffer PackParams : register(b0) {
    uint PackWidth;
    uint PackHeight;
    uint PackPad0;
    uint PackPad1;
};
[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint base = id.x * 4u;
    if (base >= PackWidth * PackHeight) return;
    uint word = PackSource.Load(base);
    [unroll]
    for (uint k = 0u; k < 4u; ++k) {
        uint index = base + k;
        if (index >= PackWidth * PackHeight) return;
        uint value = (word >> (k * 8u)) & 0xFFu;
        if (PackPad0 != 0u && index == PackPad1) value ^= 0xFFu;
        PackDest[uint2(index % PackWidth, index / PackWidth)] = value;
    }
}
)";
    const D3DCompileFn compile = LoadD3DCompile();
    if (compile == nullptr) return false;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(kSource, std::strlen(kSource), "vultra_live_pack",
                               nullptr, nullptr, "CSMain", "cs_5_0",
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &errors);
    if (errors != nullptr) errors->Release();
    return SUCCEEDED(hr) && blob != nullptr && *blob != nullptr;
}

// D3D11 only permits CopySubresourceRegion between resources of the same type,
// so buffers cannot be copied directly into a texture. This packs the live
// VB/IB/CB bytes into a temporary raw-view buffer (buffer-to-buffer copies) and
// uses a compute shader to write them into the shared R8_UINT texture.
struct LiveResourceBundle {
    ID3D11Texture2D* texture = nullptr;
    IDXGIResource1* resource = nullptr;
    HANDLE handle = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t vb_offset = 0;
    uint32_t vb_size = 0;
    uint32_t ib_offset = 0;
    uint32_t ib_size = 0;
    uint32_t cb0_offset = 0;
    uint32_t cb0_size = 0;
    uint32_t cb1_offset = 0;
    uint32_t cb1_size = 0;
    uint32_t cb2_offset = 0;
    uint32_t cb2_size = 0;
    void Release() {
        if (handle != nullptr) {
            CloseHandle(handle);
            handle = nullptr;
        }
        if (resource != nullptr) {
            resource->Release();
            resource = nullptr;
        }
        if (texture != nullptr) {
            texture->Release();
            texture = nullptr;
        }
    }
};

// Depth draw bundle: three vertex streams, one index buffer and four VS
// constant buffers packed into one shared texture.

// Process-persistent pack objects. The layout-dependent resources are reused
// while the width/height/packed size stay the same; a layout change releases
// and recreates them. The compute shader and parameter buffer are created once
// per D3D11 device.
struct LivePackCacheEntry {
    ID3D11Device* device = nullptr;
    ID3D11ComputeShader* shader = nullptr;
    ID3D11Buffer* params = nullptr;
    ID3D11Buffer* packed = nullptr;
    ID3D11ShaderResourceView* packed_srv = nullptr;
    ID3D11Texture2D* texture = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    IDXGIKeyedMutex* mutex = nullptr;
    IDXGIResource1* resource = nullptr;
    HANDLE handle = nullptr;
    uint32_t packed_size = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    void ReleaseSizeDependent() {
        if (handle != nullptr) {
            CloseHandle(handle);
            handle = nullptr;
        }
        if (resource != nullptr) {
            resource->Release();
            resource = nullptr;
        }
        if (mutex != nullptr) {
            mutex->Release();
            mutex = nullptr;
        }
        if (uav != nullptr) {
            uav->Release();
            uav = nullptr;
        }
        if (packed_srv != nullptr) {
            packed_srv->Release();
            packed_srv = nullptr;
        }
        if (packed != nullptr) {
            packed->Release();
            packed = nullptr;
        }
        if (texture != nullptr) {
            texture->Release();
            texture = nullptr;
        }
        packed_size = 0;
        width = 0;
        height = 0;
    }

    void Release() {
        ReleaseSizeDependent();
        if (shader != nullptr) {
            shader->Release();
            shader = nullptr;
        }
        if (params != nullptr) {
            params->Release();
            params = nullptr;
        }
        if (device != nullptr) {
            device->Release();
            device = nullptr;
        }
    }
};

struct LivePackCache {
    std::mutex mutex;
    LivePackCacheEntry entry;
    uint64_t hits = 0;
    uint64_t misses = 0;
};

inline LivePackCache& LivePackResources() {
    // Process-lifetime retention, consistent with the deliberately retained
    // helper module. Avoid COM/D3D teardown from a static destructor.
    static LivePackCache* cache = new LivePackCache();
    return *cache;
}

inline LivePackCache& LiveDepthPackResources() {
    // Separate cache: the depth draw has a different 3-VB/IB/4-CB layout.
    static LivePackCache* cache = new LivePackCache();
    return *cache;
}

inline void InvalidateLivePackResources() {
    LivePackCache& cache = LivePackResources();
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.entry.ReleaseSizeDependent();
}

inline void InvalidateLiveDepthPackResources() {
    LivePackCache& cache = LiveDepthPackResources();
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.entry.ReleaseSizeDependent();
}

struct LiveDepthTarget {
    ID3D11Texture2D* texture = nullptr;
    // Borrowed legacy KMT handle from IDXGIResource::GetSharedHandle. It is
    // tied to the texture lifetime and must not be passed to CloseHandle or
    // DuplicateHandle. Keep the texture alive while the handle is used.
    HANDLE handle = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;

    void Release() {
        // Do not CloseHandle the KMT handle. Releasing the texture invalidates
        // the borrowed handle.
        handle = nullptr;
        if (texture != nullptr) {
            texture->Release();
            texture = nullptr;
        }
        width = 0;
        height = 0;
        format = 0;
    }
};

// Cross-frame cache for the legacy shared depth target. The D3D11 texture and
// its borrowed KMT handle are reused while the device, extent and formats
// match; each frame copies the live depth into the cached texture.
struct LiveDepthTargetCache {
    std::mutex mutex;
    ID3D11Device* device = nullptr;
    ID3D11Texture2D* texture = nullptr;
    HANDLE handle = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t source_format = 0;
    uint32_t depth_format = 0;
    uint64_t hits = 0;
    uint64_t misses = 0;

    void Release() {
        // Releasing the texture invalidates the borrowed KMT handle.
        handle = nullptr;
        if (texture != nullptr) {
            texture->Release();
            texture = nullptr;
        }
        if (device != nullptr) {
            device->Release();
            device = nullptr;
        }
        width = 0;
        height = 0;
        source_format = 0;
        depth_format = 0;
    }
};

inline LiveDepthTargetCache& LiveDepthTargetResources() {
    // Process-lifetime retention, like the other live caches.
    static LiveDepthTargetCache* cache = new LiveDepthTargetCache();
    return *cache;
}

// Copy the live depth target into a legacy D3D11_RESOURCE_MISC_SHARED texture.
// The returned handle is a KMT handle tied to the texture; there is no keyed
// mutex. The caller must keep the texture alive while the handle is imported.
inline bool CreateSharedDepthTarget(ID3D11Device* device,
                                    ID3D11DeviceContext* context,
                                    ID3D11Texture2D* source,
                                    DXGI_FORMAT depth_format,
                                    LiveDepthTarget* out) {
    if (device == nullptr || context == nullptr || source == nullptr ||
        out == nullptr) {
        return false;
    }
    out->Release();
    D3D11_TEXTURE2D_DESC source_desc{};
    source->GetDesc(&source_desc);
    if (depth_format != DXGI_FORMAT_D32_FLOAT_S8X24_UINT ||
        source_desc.Width == 0 || source_desc.Height == 0 ||
        source_desc.MipLevels != 1 || source_desc.ArraySize != 1 ||
        source_desc.SampleDesc.Count != 1) {
        char line[128] = {};
        std::snprintf(line, sizeof(line),
                      "postdraw-live-depth=format-unsupported source=%u view=%u\n",
                      static_cast<unsigned>(source_desc.Format),
                      static_cast<unsigned>(depth_format));
        WriteDrawLine(line);
        return false;
    }

    LiveDepthTargetCache& cache = LiveDepthTargetResources();
    std::lock_guard<std::mutex> cache_lock(cache.mutex);
    const bool cache_hit =
        cache.texture != nullptr && cache.device == device &&
        cache.width == source_desc.Width && cache.height == source_desc.Height &&
        cache.source_format == static_cast<uint32_t>(source_desc.Format) &&
        cache.depth_format == static_cast<uint32_t>(depth_format);
    if (!cache_hit) {
        cache.Release();
        cache.device = device;
        if (cache.device != nullptr) cache.device->AddRef();
        D3D11_TEXTURE2D_DESC shared_desc = source_desc;
        shared_desc.Usage = D3D11_USAGE_DEFAULT;
        shared_desc.BindFlags = 0;
        shared_desc.CPUAccessFlags = 0;
        shared_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        const HRESULT create_hr =
            device->CreateTexture2D(&shared_desc, nullptr, &cache.texture);
        if (FAILED(create_hr) || cache.texture == nullptr) {
            char line[96] = {};
            std::snprintf(line, sizeof(line),
                          "postdraw-live-depth=create-failed hr=0x%08X\n",
                          static_cast<unsigned>(create_hr));
            WriteDrawLine(line);
            cache.Release();
            return false;
        }
        IDXGIResource* legacy_resource = nullptr;
        if (FAILED(cache.texture->QueryInterface(
                IID_PPV_ARGS(&legacy_resource))) ||
            legacy_resource == nullptr ||
            FAILED(legacy_resource->GetSharedHandle(&cache.handle)) ||
            cache.handle == nullptr) {
            WriteDrawLine("postdraw-live-depth=handle-failed\n");
            if (legacy_resource != nullptr) legacy_resource->Release();
            cache.Release();
            return false;
        }
        legacy_resource->Release();
        cache.width = shared_desc.Width;
        cache.height = shared_desc.Height;
        cache.source_format = static_cast<uint32_t>(shared_desc.Format);
        cache.depth_format = static_cast<uint32_t>(depth_format);
        ++cache.misses;
        WriteDrawLine("postdraw-live-depth-cache=miss\n");
    } else {
        ++cache.hits;
        WriteDrawLine("postdraw-live-depth-cache=hit\n");
    }

    context->CopyResource(cache.texture, source);
    if (!WaitForD3D11Queue(context)) {
        WriteDrawLine("postdraw-live-depth=copy-failed\n");
        cache.Release();
        return false;
    }
    cache.texture->AddRef();
    out->texture = cache.texture;
    out->handle = cache.handle;
    out->width = cache.width;
    out->height = cache.height;
    out->format = cache.depth_format;
    char cache_line[128] = {};
    std::snprintf(cache_line, sizeof(cache_line),
                  "postdraw-live-depth-cache-stats hits=%llu misses=%llu\n",
                  static_cast<unsigned long long>(cache.hits),
                  static_cast<unsigned long long>(cache.misses));
    WriteDrawLine(cache_line);
    return true;
}

inline bool PackLiveResourcesIntoSharedTexture(
    ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Buffer* vb,
    ID3D11Buffer* ib, ID3D11Buffer* const cbs[3], uint32_t vb_size,
    uint32_t ib_size, uint32_t cb0_size, uint32_t cb1_size, uint32_t cb2_size,
    bool poison, uint32_t poison_offset, uint32_t acquire_key,
    uint32_t release_key, LiveResourceBundle* bundle) {
    if (device == nullptr || context == nullptr || vb == nullptr || ib == nullptr ||
        cbs == nullptr || cbs[0] == nullptr || cbs[1] == nullptr ||
        cbs[2] == nullptr || bundle == nullptr) {
        return false;
    }
    LiveBundleLayout layout;
    if (!ComputeLiveBundleLayout(vb_size, ib_size, cb0_size, cb1_size, cb2_size,
                                 &layout)) {
        WriteDrawLine("postdraw-live-resources=too-large\n");
        return false;
    }
    const uint32_t vb_offset = layout.vb_offset;
    const uint32_t ib_offset = layout.ib_offset;
    const uint32_t cb0_offset = layout.cb0_offset;
    const uint32_t cb1_offset = layout.cb1_offset;
    const uint32_t cb2_offset = layout.cb2_offset;
    const uint32_t width = layout.width;
    const uint32_t height = layout.height;
    const uint32_t packed_size = layout.packed_size;
    const UINT dispatch_groups = layout.dispatch_groups;

    LivePackCache& cache = LivePackResources();
    std::lock_guard<std::mutex> cache_lock(cache.mutex);
    LivePackCacheEntry& entry = cache.entry;
    if (entry.device != device) {
        entry.Release();
        entry.device = device;
        if (entry.device != nullptr) entry.device->AddRef();
    }
    if (entry.shader == nullptr) {
        ID3DBlob* shader_blob = nullptr;
        if (!CompileLivePackShader(&shader_blob)) {
            WriteDrawLine("postdraw-live-resources=shader-compile-failed\n");
            return false;
        }
        const HRESULT shader_hr = device->CreateComputeShader(
            shader_blob->GetBufferPointer(), shader_blob->GetBufferSize(), nullptr,
            &entry.shader);
        shader_blob->Release();
        if (FAILED(shader_hr) || entry.shader == nullptr) {
            entry.shader = nullptr;
            WriteDrawLine("postdraw-live-resources=shader-create-failed\n");
            return false;
        }
    }
    if (entry.params == nullptr) {
        D3D11_BUFFER_DESC params_desc{};
        params_desc.ByteWidth = 16;
        params_desc.Usage = D3D11_USAGE_DEFAULT;
        params_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const HRESULT params_hr =
            device->CreateBuffer(&params_desc, nullptr, &entry.params);
        if (FAILED(params_hr) || entry.params == nullptr) {
            entry.params = nullptr;
            WriteDrawLine("postdraw-live-resources=params-failed\n");
            return false;
        }
    }

    const bool layout_hit = entry.texture != nullptr &&
                            entry.width == width && entry.height == height &&
                            entry.packed_size == packed_size;
    if (!layout_hit) {
        entry.ReleaseSizeDependent();
        D3D11_TEXTURE2D_DESC texture_desc{};
        texture_desc.Width = width;
        texture_desc.Height = height;
        texture_desc.MipLevels = 1;
        texture_desc.ArraySize = 1;
        texture_desc.Format = DXGI_FORMAT_R8_UINT;
        texture_desc.SampleDesc.Count = 1;
        texture_desc.Usage = D3D11_USAGE_DEFAULT;
        texture_desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        texture_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                                 D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        HRESULT hr =
            device->CreateTexture2D(&texture_desc, nullptr, &entry.texture);
        if (FAILED(hr) || entry.texture == nullptr) {
            char line[96] = {};
            std::snprintf(line, sizeof(line),
                          "postdraw-live-resources=create-failed hr=0x%08X\n",
                          static_cast<unsigned>(hr));
            WriteDrawLine(line);
            entry.ReleaseSizeDependent();
            return false;
        }
        D3D11_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
        uav_desc.Format = DXGI_FORMAT_R8_UINT;
        uav_desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        uav_desc.Texture2D.MipSlice = 0;
        hr = device->CreateUnorderedAccessView(entry.texture, &uav_desc,
                                               &entry.uav);
        if (FAILED(hr) || entry.uav == nullptr) {
            WriteDrawLine("postdraw-live-resources=uav-failed\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        D3D11_BUFFER_DESC packed_desc{};
        packed_desc.ByteWidth = packed_size;
        packed_desc.Usage = D3D11_USAGE_DEFAULT;
        packed_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        packed_desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        hr = device->CreateBuffer(&packed_desc, nullptr, &entry.packed);
        if (FAILED(hr) || entry.packed == nullptr) {
            WriteDrawLine("postdraw-live-resources=pack-buffer-failed\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC packed_srv_desc{};
        packed_srv_desc.Format = DXGI_FORMAT_R32_TYPELESS;
        packed_srv_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        packed_srv_desc.BufferEx.FirstElement = 0;
        packed_srv_desc.BufferEx.NumElements = packed_size / 4;
        packed_srv_desc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        hr = device->CreateShaderResourceView(entry.packed, &packed_srv_desc,
                                              &entry.packed_srv);
        if (FAILED(hr) || entry.packed_srv == nullptr) {
            WriteDrawLine("postdraw-live-resources=pack-srv-failed\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        if (FAILED(entry.texture->QueryInterface(IID_PPV_ARGS(&entry.mutex))) ||
            entry.mutex == nullptr) {
            WriteDrawLine("postdraw-live-resources=mutex-missing\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        if (FAILED(entry.texture->QueryInterface(IID_PPV_ARGS(&entry.resource))) ||
            entry.resource == nullptr ||
            FAILED(entry.resource->CreateSharedHandle(
                nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                nullptr, &entry.handle)) ||
            entry.handle == nullptr) {
            WriteDrawLine("postdraw-live-resources=handle-failed\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        entry.width = width;
        entry.height = height;
        entry.packed_size = packed_size;
        ++cache.misses;
        WriteDrawLine("postdraw-live-resources=cache-miss\n");
    } else {
        ++cache.hits;
        WriteDrawLine("postdraw-live-resources=cache-hit\n");
    }

    ID3D11ComputeShader* old_shader = nullptr;
    ID3D11ClassInstance* old_instances[256] = {};
    UINT old_instance_count = 0;
    ID3D11ShaderResourceView* old_srv = nullptr;
    ID3D11UnorderedAccessView* old_uav = nullptr;
    ID3D11Buffer* old_params = nullptr;
    ID3D11Predicate* old_predication = nullptr;
    BOOL old_predication_value = FALSE;
    bool old_shader_saved = false;
    bool old_srv_saved = false;
    bool old_uav_saved = false;
    bool old_params_saved = false;
    bool predication_saved = false;
    const auto cleanup = [&]() {
        if (predication_saved) {
            context->SetPredication(old_predication, old_predication_value);
            predication_saved = false;
        }
        if (old_predication != nullptr) old_predication->Release();
        for (UINT i = 0; i < old_instance_count && i < 256; ++i) {
            if (old_instances[i] != nullptr) old_instances[i]->Release();
        }
        old_instance_count = 0;
        if (old_shader_saved && old_shader != nullptr) old_shader->Release();
        if (old_srv_saved && old_srv != nullptr) old_srv->Release();
        if (old_uav_saved && old_uav != nullptr) old_uav->Release();
        if (old_params_saved && old_params != nullptr) old_params->Release();
    };

    if (entry.mutex == nullptr) {
        WriteDrawLine("postdraw-live-resources=acquire-failed\n");
        entry.ReleaseSizeDependent();
        cleanup();
        return false;
    }
    const HRESULT acquire = entry.mutex->AcquireSync(acquire_key, 5000);
    if (acquire != S_OK && acquire != WAIT_ABANDONED) {
        WriteDrawLine("postdraw-live-resources=acquire-failed\n");
        entry.ReleaseSizeDependent();
        cleanup();
        return false;
    }

    // The pack uses predicated commands, so save the compute state and disable
    // predication around the update, copies and dispatch.
    old_instance_count = 256;
    context->CSGetShader(&old_shader, old_instances, &old_instance_count);
    old_shader_saved = true;
    if (old_instance_count > 256) old_instance_count = 256;
    context->CSGetShaderResources(0, 1, &old_srv);
    old_srv_saved = true;
    context->CSGetUnorderedAccessViews(0, 1, &old_uav);
    old_uav_saved = true;
    context->CSGetConstantBuffers(0, 1, &old_params);
    old_params_saved = true;
    context->GetPredication(&old_predication, &old_predication_value);
    context->SetPredication(nullptr, FALSE);
    predication_saved = true;

    const uint32_t effective_poison_offset =
        poison ? ib_offset + 13u : poison_offset;
    const uint32_t param_values[4] = {width, height, poison ? 1u : 0u,
                                      effective_poison_offset};
    context->UpdateSubresource(entry.params, 0, nullptr, param_values, 0, 0);
    if (poison) WriteDrawLine("postdraw-live-resources=poison\n");

    const auto copy = [&](ID3D11Buffer* source, uint32_t destination_offset,
                          uint32_t size) {
        D3D11_BOX box{};
        box.left = 0;
        box.right = size;
        box.top = 0;
        box.bottom = 1;
        box.front = 0;
        box.back = 1;
        context->CopySubresourceRegion(entry.packed, 0, destination_offset, 0, 0,
                                       source, 0, &box);
    };
    copy(vb, vb_offset, vb_size);
    copy(ib, ib_offset, ib_size);
    copy(cbs[0], cb0_offset, cb0_size);
    copy(cbs[1], cb1_offset, cb1_size);
    copy(cbs[2], cb2_offset, cb2_size);

    ID3D11ShaderResourceView* bind_srv = entry.packed_srv;
    ID3D11UnorderedAccessView* bind_uav = entry.uav;
    ID3D11Buffer* bind_params = entry.params;
    context->CSSetShader(entry.shader, nullptr, 0);
    context->CSSetShaderResources(0, 1, &bind_srv);
    context->CSSetUnorderedAccessViews(0, 1, &bind_uav, nullptr);
    context->CSSetConstantBuffers(0, 1, &bind_params);
    context->Dispatch(dispatch_groups, 1, 1);

    ID3D11ShaderResourceView* null_srv = nullptr;
    ID3D11UnorderedAccessView* null_uav = nullptr;
    context->CSSetShaderResources(0, 1, &null_srv);
    context->CSSetUnorderedAccessViews(0, 1, &null_uav, nullptr);
    context->CSSetShader(old_shader,
                         old_shader != nullptr ? old_instances : nullptr,
                         old_shader != nullptr ? old_instance_count : 0);
    context->CSSetShaderResources(0, 1, &old_srv);
    context->CSSetUnorderedAccessViews(0, 1, &old_uav, nullptr);
    context->CSSetConstantBuffers(0, 1, &old_params);
    context->SetPredication(old_predication, old_predication_value);
    predication_saved = false;

    if (FAILED(entry.mutex->ReleaseSync(release_key))) {
        WriteDrawLine("postdraw-live-resources=release-failed\n");
        entry.ReleaseSizeDependent();
        cleanup();
        return false;
    }
    if (!WaitForD3D11Queue(context)) {
        WriteDrawLine("postdraw-live-resources=copy-failed\n");
        entry.ReleaseSizeDependent();
        cleanup();
        return false;
    }

    HANDLE duplicate_handle = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), entry.handle, GetCurrentProcess(),
                         &duplicate_handle, 0, FALSE, DUPLICATE_SAME_ACCESS) ||
        duplicate_handle == nullptr) {
        WriteDrawLine("postdraw-live-resources=handle-duplicate-failed\n");
        cleanup();
        return false;
    }
    bundle->width = width;
    bundle->height = height;
    bundle->vb_offset = vb_offset;
    bundle->vb_size = vb_size;
    bundle->ib_offset = ib_offset;
    bundle->ib_size = ib_size;
    bundle->cb0_offset = cb0_offset;
    bundle->cb0_size = cb0_size;
    bundle->cb1_offset = cb1_offset;
    bundle->cb1_size = cb1_size;
    bundle->cb2_offset = cb2_offset;
    bundle->cb2_size = cb2_size;
    entry.texture->AddRef();
    entry.resource->AddRef();
    bundle->texture = entry.texture;
    bundle->resource = entry.resource;
    bundle->handle = duplicate_handle;
    char cache_line[128] = {};
    std::snprintf(cache_line, sizeof(cache_line),
                  "postdraw-live-resources-cache hits=%llu misses=%llu\n",
                  static_cast<unsigned long long>(cache.hits),
                  static_cast<unsigned long long>(cache.misses));
    WriteDrawLine(cache_line);
    cleanup();
    return true;
}

inline bool PackLiveDepthResourcesIntoSharedTexture(
    ID3D11Device* device, ID3D11DeviceContext* context,
    ID3D11Buffer* const vbs[3], ID3D11Buffer* ib,
    ID3D11Buffer* const cbs[4], const uint32_t vb_sizes[3],
    const uint32_t vb_strides[3], uint32_t ib_size,
    const uint32_t cb_sizes[4], bool poison, uint32_t poison_offset,
    uint32_t acquire_key, uint32_t release_key,
    LiveDepthResourceBundle* bundle) {
    if (device == nullptr || context == nullptr || vbs == nullptr ||
        ib == nullptr || cbs == nullptr || vb_sizes == nullptr ||
        vb_strides == nullptr || cb_sizes == nullptr || bundle == nullptr) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        if (vbs[i] == nullptr) return false;
    }
    for (int i = 0; i < 4; ++i) {
        if (cbs[i] == nullptr) return false;
    }
    LiveDepthBundleLayout layout;
    if (!ComputeLiveDepthBundleLayout(vb_sizes, ib_size, cb_sizes, &layout)) {
        WriteDrawLine("postdraw-live-depth-resources=too-large\n");
        return false;
    }
    const uint32_t width = layout.width;
    const uint32_t height = layout.height;
    const uint32_t packed_size = layout.packed_size;
    const UINT dispatch_groups = layout.dispatch_groups;

    LivePackCache& cache = LiveDepthPackResources();
    std::lock_guard<std::mutex> cache_lock(cache.mutex);
    LivePackCacheEntry& entry = cache.entry;
    if (entry.device != device) {
        entry.Release();
        entry.device = device;
        if (entry.device != nullptr) entry.device->AddRef();
    }
    if (entry.shader == nullptr) {
        ID3DBlob* shader_blob = nullptr;
        if (!CompileLivePackShader(&shader_blob)) {
            WriteDrawLine("postdraw-live-depth-resources=shader-compile-failed\n");
            return false;
        }
        const HRESULT shader_hr = device->CreateComputeShader(
            shader_blob->GetBufferPointer(), shader_blob->GetBufferSize(), nullptr,
            &entry.shader);
        shader_blob->Release();
        if (FAILED(shader_hr) || entry.shader == nullptr) {
            entry.shader = nullptr;
            WriteDrawLine("postdraw-live-depth-resources=shader-create-failed\n");
            return false;
        }
    }
    if (entry.params == nullptr) {
        D3D11_BUFFER_DESC params_desc{};
        params_desc.ByteWidth = 16;
        params_desc.Usage = D3D11_USAGE_DEFAULT;
        params_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const HRESULT params_hr =
            device->CreateBuffer(&params_desc, nullptr, &entry.params);
        if (FAILED(params_hr) || entry.params == nullptr) {
            entry.params = nullptr;
            WriteDrawLine("postdraw-live-depth-resources=params-failed\n");
            return false;
        }
    }

    const bool layout_hit = entry.texture != nullptr &&
                            entry.width == width && entry.height == height &&
                            entry.packed_size == packed_size;
    if (!layout_hit) {
        entry.ReleaseSizeDependent();
        D3D11_TEXTURE2D_DESC texture_desc{};
        texture_desc.Width = width;
        texture_desc.Height = height;
        texture_desc.MipLevels = 1;
        texture_desc.ArraySize = 1;
        texture_desc.Format = DXGI_FORMAT_R8_UINT;
        texture_desc.SampleDesc.Count = 1;
        texture_desc.Usage = D3D11_USAGE_DEFAULT;
        texture_desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        texture_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                                 D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        HRESULT hr =
            device->CreateTexture2D(&texture_desc, nullptr, &entry.texture);
        if (FAILED(hr) || entry.texture == nullptr) {
            char line[96] = {};
            std::snprintf(line, sizeof(line),
                          "postdraw-live-depth-resources=create-failed hr=0x%08X\n",
                          static_cast<unsigned>(hr));
            WriteDrawLine(line);
            entry.ReleaseSizeDependent();
            return false;
        }
        D3D11_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
        uav_desc.Format = DXGI_FORMAT_R8_UINT;
        uav_desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        uav_desc.Texture2D.MipSlice = 0;
        hr = device->CreateUnorderedAccessView(entry.texture, &uav_desc,
                                               &entry.uav);
        if (FAILED(hr) || entry.uav == nullptr) {
            WriteDrawLine("postdraw-live-depth-resources=uav-failed\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        D3D11_BUFFER_DESC packed_desc{};
        packed_desc.ByteWidth = packed_size;
        packed_desc.Usage = D3D11_USAGE_DEFAULT;
        packed_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        packed_desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        hr = device->CreateBuffer(&packed_desc, nullptr, &entry.packed);
        if (FAILED(hr) || entry.packed == nullptr) {
            WriteDrawLine("postdraw-live-depth-resources=pack-buffer-failed\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC packed_srv_desc{};
        packed_srv_desc.Format = DXGI_FORMAT_R32_TYPELESS;
        packed_srv_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        packed_srv_desc.BufferEx.FirstElement = 0;
        packed_srv_desc.BufferEx.NumElements = packed_size / 4;
        packed_srv_desc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        hr = device->CreateShaderResourceView(entry.packed, &packed_srv_desc,
                                              &entry.packed_srv);
        if (FAILED(hr) || entry.packed_srv == nullptr) {
            WriteDrawLine("postdraw-live-depth-resources=pack-srv-failed\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        if (FAILED(entry.texture->QueryInterface(IID_PPV_ARGS(&entry.mutex))) ||
            entry.mutex == nullptr) {
            WriteDrawLine("postdraw-live-depth-resources=mutex-missing\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        if (FAILED(entry.texture->QueryInterface(IID_PPV_ARGS(&entry.resource))) ||
            entry.resource == nullptr ||
            FAILED(entry.resource->CreateSharedHandle(
                nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                nullptr, &entry.handle)) ||
            entry.handle == nullptr) {
            WriteDrawLine("postdraw-live-depth-resources=handle-failed\n");
            entry.ReleaseSizeDependent();
            return false;
        }
        entry.width = width;
        entry.height = height;
        entry.packed_size = packed_size;
        ++cache.misses;
        WriteDrawLine("postdraw-live-depth-resources=cache-miss\n");
    } else {
        ++cache.hits;
        WriteDrawLine("postdraw-live-depth-resources=cache-hit\n");
    }

    ID3D11ComputeShader* old_shader = nullptr;
    ID3D11ClassInstance* old_instances[256] = {};
    UINT old_instance_count = 0;
    ID3D11ShaderResourceView* old_srv = nullptr;
    ID3D11UnorderedAccessView* old_uav = nullptr;
    ID3D11Buffer* old_params = nullptr;
    ID3D11Predicate* old_predication = nullptr;
    BOOL old_predication_value = FALSE;
    bool old_shader_saved = false;
    bool old_srv_saved = false;
    bool old_uav_saved = false;
    bool old_params_saved = false;
    bool predication_saved = false;
    const auto cleanup = [&]() {
        if (predication_saved) {
            context->SetPredication(old_predication, old_predication_value);
            predication_saved = false;
        }
        if (old_predication != nullptr) old_predication->Release();
        for (UINT i = 0; i < old_instance_count && i < 256; ++i) {
            if (old_instances[i] != nullptr) old_instances[i]->Release();
        }
        old_instance_count = 0;
        if (old_shader_saved && old_shader != nullptr) old_shader->Release();
        if (old_srv_saved && old_srv != nullptr) old_srv->Release();
        if (old_uav_saved && old_uav != nullptr) old_uav->Release();
        if (old_params_saved && old_params != nullptr) old_params->Release();
    };

    if (entry.mutex == nullptr) {
        WriteDrawLine("postdraw-live-depth-resources=acquire-failed\n");
        entry.ReleaseSizeDependent();
        cleanup();
        return false;
    }
    const HRESULT acquire = entry.mutex->AcquireSync(acquire_key, 5000);
    if (acquire != S_OK && acquire != WAIT_ABANDONED) {
        WriteDrawLine("postdraw-live-depth-resources=acquire-failed\n");
        entry.ReleaseSizeDependent();
        cleanup();
        return false;
    }

    old_instance_count = 256;
    context->CSGetShader(&old_shader, old_instances, &old_instance_count);
    old_shader_saved = true;
    if (old_instance_count > 256) old_instance_count = 256;
    context->CSGetShaderResources(0, 1, &old_srv);
    old_srv_saved = true;
    context->CSGetUnorderedAccessViews(0, 1, &old_uav);
    old_uav_saved = true;
    context->CSGetConstantBuffers(0, 1, &old_params);
    old_params_saved = true;
    context->GetPredication(&old_predication, &old_predication_value);
    context->SetPredication(nullptr, FALSE);
    predication_saved = true;

    const uint32_t effective_poison_offset =
        poison ? layout.ib_offset : poison_offset;
    const uint32_t param_values[4] = {width, height, poison ? 1u : 0u,
                                      effective_poison_offset};
    context->UpdateSubresource(entry.params, 0, nullptr, param_values, 0, 0);
    if (poison) WriteDrawLine("postdraw-live-depth-resources=poison\n");

    const auto copy = [&](ID3D11Buffer* source, uint32_t destination_offset,
                          uint32_t size) {
        D3D11_BOX box{};
        box.left = 0;
        box.right = size;
        box.top = 0;
        box.bottom = 1;
        box.front = 0;
        box.back = 1;
        context->CopySubresourceRegion(entry.packed, 0, destination_offset, 0, 0,
                                       source, 0, &box);
    };
    for (int i = 0; i < 3; ++i) {
        copy(vbs[i], layout.vb_offset[i], layout.vb_size[i]);
    }
    copy(ib, layout.ib_offset, layout.ib_size);
    for (int i = 0; i < 4; ++i) {
        copy(cbs[i], layout.cb_offset[i], layout.cb_size[i]);
    }

    ID3D11ShaderResourceView* bind_srv = entry.packed_srv;
    ID3D11UnorderedAccessView* bind_uav = entry.uav;
    ID3D11Buffer* bind_params = entry.params;
    context->CSSetShader(entry.shader, nullptr, 0);
    context->CSSetShaderResources(0, 1, &bind_srv);
    context->CSSetUnorderedAccessViews(0, 1, &bind_uav, nullptr);
    context->CSSetConstantBuffers(0, 1, &bind_params);
    context->Dispatch(dispatch_groups, 1, 1);

    ID3D11ShaderResourceView* null_srv = nullptr;
    ID3D11UnorderedAccessView* null_uav = nullptr;
    context->CSSetShaderResources(0, 1, &null_srv);
    context->CSSetUnorderedAccessViews(0, 1, &null_uav, nullptr);
    context->CSSetShader(old_shader,
                         old_shader != nullptr ? old_instances : nullptr,
                         old_shader != nullptr ? old_instance_count : 0);
    context->CSSetShaderResources(0, 1, &old_srv);
    context->CSSetUnorderedAccessViews(0, 1, &old_uav, nullptr);
    context->CSSetConstantBuffers(0, 1, &old_params);
    context->SetPredication(old_predication, old_predication_value);
    predication_saved = false;

    if (FAILED(entry.mutex->ReleaseSync(release_key))) {
        WriteDrawLine("postdraw-live-depth-resources=release-failed\n");
        entry.ReleaseSizeDependent();
        cleanup();
        return false;
    }
    if (!WaitForD3D11Queue(context)) {
        WriteDrawLine("postdraw-live-depth-resources=copy-failed\n");
        entry.ReleaseSizeDependent();
        cleanup();
        return false;
    }

    HANDLE duplicate_handle = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), entry.handle, GetCurrentProcess(),
                         &duplicate_handle, 0, FALSE, DUPLICATE_SAME_ACCESS) ||
        duplicate_handle == nullptr) {
        WriteDrawLine("postdraw-live-depth-resources=handle-duplicate-failed\n");
        cleanup();
        return false;
    }
    bundle->width = width;
    bundle->height = height;
    for (int i = 0; i < 3; ++i) {
        bundle->vb_offset[i] = layout.vb_offset[i];
        bundle->vb_size[i] = layout.vb_size[i];
        bundle->vb_stride[i] = vb_strides[i];
    }
    bundle->ib_offset = layout.ib_offset;
    bundle->ib_size = layout.ib_size;
    for (int i = 0; i < 4; ++i) {
        bundle->cb_offset[i] = layout.cb_offset[i];
        bundle->cb_size[i] = layout.cb_size[i];
    }
    entry.texture->AddRef();
    entry.resource->AddRef();
    bundle->texture = entry.texture;
    bundle->resource = entry.resource;
    bundle->handle = duplicate_handle;
    char cache_line[128] = {};
    std::snprintf(cache_line, sizeof(cache_line),
                  "postdraw-live-depth-resources-cache hits=%llu misses=%llu\n",
                  static_cast<unsigned long long>(cache.hits),
                  static_cast<unsigned long long>(cache.misses));
    WriteDrawLine(cache_line);
    cleanup();
    return true;
}

inline bool MakePostDrawObjects(ID3D11Device* device,
                                PostDrawReplacement* post,
                                DXGI_FORMAT color_format,
                                std::string* error) {
    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    if (!CompilePostDrawShader("VSMain", "vs_5_0", &vs_blob) ||
        !CompilePostDrawShader("PSMain", "ps_5_0", &ps_blob)) {
        if (error) *error = "post-draw shader compilation failed";
        if (vs_blob != nullptr) vs_blob->Release();
        if (ps_blob != nullptr) ps_blob->Release();
        return false;
    }
    HRESULT hr = device->CreateVertexShader(vs_blob->GetBufferPointer(),
                                            vs_blob->GetBufferSize(), nullptr,
                                            &post->vs);
    if (SUCCEEDED(hr)) {
        hr = device->CreatePixelShader(ps_blob->GetBufferPointer(),
                                       ps_blob->GetBufferSize(), nullptr,
                                       &post->ps);
    }
    vs_blob->Release();
    ps_blob->Release();
    if (FAILED(hr)) {
        if (error) *error = "post-draw shader creation failed";
        return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC color_srv_desc{};
    color_srv_desc.Format =
        color_format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
            ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
            : DXGI_FORMAT_R8G8B8A8_UNORM;
    color_srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    color_srv_desc.Texture2D.MipLevels = 1;
    hr = device->CreateShaderResourceView(post->color, &color_srv_desc,
                                          &post->color_srv);
    D3D11_SHADER_RESOURCE_VIEW_DESC flag_srv_desc{};
    flag_srv_desc.Format = DXGI_FORMAT_R8_UINT;
    flag_srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    flag_srv_desc.Texture2D.MipLevels = 1;
    if (SUCCEEDED(hr)) {
        hr = device->CreateShaderResourceView(post->flag, &flag_srv_desc,
                                              &post->flag_srv);
    }
    if (FAILED(hr)) {
        if (error) *error = "post-draw SRV creation failed";
        return false;
    }
    CD3D11_SAMPLER_DESC sampler_desc(D3D11_DEFAULT);
    sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
    hr = device->CreateSamplerState(&sampler_desc, &post->sampler);
    CD3D11_BLEND_DESC blend_desc(D3D11_DEFAULT);
    blend_desc.RenderTarget[0].BlendEnable = FALSE;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&blend_desc, &post->blend);
    CD3D11_DEPTH_STENCIL_DESC depth_desc(D3D11_DEFAULT);
    depth_desc.DepthEnable = FALSE;
    depth_desc.StencilEnable = FALSE;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&depth_desc, &post->depth);
    CD3D11_RASTERIZER_DESC raster_desc(D3D11_DEFAULT);
    raster_desc.CullMode = D3D11_CULL_NONE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&raster_desc, &post->raster);
    if (FAILED(hr)) {
        if (error) *error = "post-draw state creation failed";
        return false;
    }
    return true;
}

inline bool WaitForD3D11Queue(ID3D11DeviceContext* context) {
    if (context == nullptr) return false;
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (device == nullptr) return false;
    D3D11_QUERY_DESC desc{};
    desc.Query = D3D11_QUERY_EVENT;
    ID3D11Query* query = nullptr;
    if (FAILED(device->CreateQuery(&desc, &query)) || query == nullptr) {
        device->Release();
        return false;
    }
    device->Release();
    context->End(query);
    context->Flush();
    HRESULT result = S_FALSE;
    for (int i = 0; i < 5000 && result == S_FALSE; ++i) {
        result = context->GetData(query, nullptr, 0, 0);
        if (result == S_FALSE) Sleep(1);
    }
    query->Release();
    return result == S_OK;
}

inline bool ReadColorTextureChecksum(ID3D11Device* device,
                                     ID3D11DeviceContext* context,
                                     ID3D11Texture2D* texture,
                                     DXGI_FORMAT format, uint32_t width,
                                     uint32_t height, GpuChecksum* checksum,
                                     std::string* error) {
    if (device == nullptr || context == nullptr || texture == nullptr ||
        checksum == nullptr || width == 0 || height == 0) {
        if (error) *error = "invalid color readback arguments";
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging)) ||
        staging == nullptr) {
        if (error) *error = "color readback staging creation failed";
        return false;
    }
    context->CopyResource(staging, texture);
    context->Flush();
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        staging->Release();
        if (error) *error = "color readback map failed";
        return false;
    }
    const size_t row_bytes = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> pixels(row_bytes * height);
    for (uint32_t y = 0; y < height; ++y) {
        const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                          static_cast<size_t>(y) * mapped.RowPitch;
        std::memcpy(pixels.data() + static_cast<size_t>(y) * row_bytes, row,
                    row_bytes);
    }
    context->Unmap(staging, 0);
    staging->Release();
    *checksum = ComputeGpuChecksum(pixels.data(), pixels.size());
    return true;
}

// Fullscreen single-sample -> MSAA target write. The pixel shader uses
// Texture2D.Load so the sRGB SRV/RTV round trip preserves the encoded bytes.
// The blit requires its target to already be the sole bound RTV and draws with
// that OM state. It deliberately does not query or rebind OM UAVs: rebinding
// render targets would implicitly unbind UAV slots below the new RTV count
// (D3D11_KEEP_UNORDERED_ACCESS_VIEWS only preserves slots >= the new count), and
// the no-rebind contract preserves the existing bindings without a save/restore
// round trip. The state the blit explicitly binds is saved and restored, and the
// proxy's draw hook is bypassed so the blit cannot leak bindings or ordinals
// into the next game draw.
inline bool BlitColorTextureToRtv(ID3D11Device* device,
                                  ID3D11DeviceContext* context,
                                  ID3D11RenderTargetView* target,
                                  ID3D11Texture2D* source, uint32_t width,
                                  uint32_t height, std::string* error) {
    if (device == nullptr || context == nullptr || target == nullptr ||
        source == nullptr) {
        if (error) *error = "invalid color blit arguments";
        return false;
    }
    // Fail closed unless the draw target is the only bound RTV. The blit does
    // not call OMSetRenderTargets* or rebind OM UAVs: such a call would
    // implicitly unbind UAV slots below the new RTV count
    // (D3D11_KEEP_UNORDERED_ACCESS_VIEWS only preserves slots >= the new count),
    // and preserving the existing OM state is simpler and safer than a UAV
    // query/restore round trip.
    ID3D11RenderTargetView* bound_rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* bound_dsv = nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,
                                bound_rtvs, &bound_dsv);
    UINT bound_rtv_count = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (bound_rtvs[i] != nullptr) bound_rtv_count = i + 1;
    }
    const bool target_is_sole_rtv =
        bound_rtv_count == 1 && bound_rtvs[0] == target;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (bound_rtvs[i] != nullptr) bound_rtvs[i]->Release();
    }
    if (bound_dsv != nullptr) bound_dsv->Release();
    if (!target_is_sole_rtv) {
        if (error) *error =
            "aperture blit requires the target to be the sole bound render target";
        return false;
    }
    const auto compile = LoadD3DCompile();
    if (compile == nullptr) {
        if (error) *error = "D3DCompile is unavailable";
        return false;
    }
    static const char* kVsSource =
        "struct VSOut { float4 pos : SV_Position; };\n"
        "VSOut main(uint id : SV_VertexID) {\n"
        "  float2 uv = float2((id << 1) & 2, id & 2);\n"
        "  VSOut o; o.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0); return o;\n"
        "}\n";
    static const char* kPsSource =
        "Texture2D<float4> src : register(t0);\n"
        "float4 main(float4 pos : SV_Position) : SV_Target {\n"
        "  return src.Load(int3((int2)pos.xy, 0));\n"
        "}\n";
    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT hr = compile(kVsSource, std::strlen(kVsSource), "aperture_blit_vs",
                         nullptr, nullptr, "main", "vs_5_0", 0, 0, &vs_blob,
                         &errors);
    if (errors != nullptr) errors->Release();
    errors = nullptr;
    if (SUCCEEDED(hr)) {
        hr = compile(kPsSource, std::strlen(kPsSource), "aperture_blit_ps",
                     nullptr, nullptr, "main", "ps_5_0", 0, 0, &ps_blob,
                     &errors);
    }
    if (errors != nullptr) errors->Release();
    if (FAILED(hr) || vs_blob == nullptr || ps_blob == nullptr) {
        if (vs_blob != nullptr) vs_blob->Release();
        if (ps_blob != nullptr) ps_blob->Release();
        if (error) *error = "aperture blit shader compilation failed";
        return false;
    }
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    hr = device->CreateVertexShader(vs_blob->GetBufferPointer(),
                                    vs_blob->GetBufferSize(), nullptr, &vs);
    if (SUCCEEDED(hr)) {
        hr = device->CreatePixelShader(ps_blob->GetBufferPointer(),
                                       ps_blob->GetBufferSize(), nullptr, &ps);
    }
    vs_blob->Release();
    ps_blob->Release();
    if (FAILED(hr) || vs == nullptr || ps == nullptr) {
        if (vs != nullptr) vs->Release();
        if (ps != nullptr) ps->Release();
        if (error) *error = "aperture blit shader creation failed";
        return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv_desc.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView* srv = nullptr;
    hr = device->CreateShaderResourceView(source, &srv_desc, &srv);
    CD3D11_RASTERIZER_DESC raster_desc(D3D11_DEFAULT);
    raster_desc.CullMode = D3D11_CULL_NONE;
    ID3D11RasterizerState* raster = nullptr;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&raster_desc, &raster);
    CD3D11_DEPTH_STENCIL_DESC depth_desc(D3D11_DEFAULT);
    depth_desc.DepthEnable = FALSE;
    depth_desc.StencilEnable = FALSE;
    ID3D11DepthStencilState* depth = nullptr;
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilState(&depth_desc, &depth);
    D3D11_BLEND_DESC blend_desc{};
    blend_desc.RenderTarget[0].BlendEnable = FALSE;
    blend_desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState* blend = nullptr;
    if (SUCCEEDED(hr)) hr = device->CreateBlendState(&blend_desc, &blend);
    if (FAILED(hr) || srv == nullptr || raster == nullptr || depth == nullptr ||
        blend == nullptr) {
        if (srv != nullptr) srv->Release();
        if (raster != nullptr) raster->Release();
        if (depth != nullptr) depth->Release();
        if (blend != nullptr) blend->Release();
        vs->Release();
        ps->Release();
        if (error) *error = "aperture blit state creation failed";
        return false;
    }

    ID3D11VertexShader* saved_vs = nullptr;
    ID3D11PixelShader* saved_ps = nullptr;
    ID3D11GeometryShader* saved_gs = nullptr;
    ID3D11HullShader* saved_hs = nullptr;
    ID3D11DomainShader* saved_ds = nullptr;
    ID3D11ClassInstance* saved_vs_instances[256] = {};
    ID3D11ClassInstance* saved_ps_instances[256] = {};
    ID3D11ClassInstance* saved_gs_instances[256] = {};
    ID3D11ClassInstance* saved_hs_instances[256] = {};
    ID3D11ClassInstance* saved_ds_instances[256] = {};
    UINT saved_vs_count = 256;
    UINT saved_ps_count = 256;
    UINT saved_gs_count = 256;
    UINT saved_hs_count = 256;
    UINT saved_ds_count = 256;
    context->VSGetShader(&saved_vs, saved_vs_instances, &saved_vs_count);
    context->PSGetShader(&saved_ps, saved_ps_instances, &saved_ps_count);
    context->GSGetShader(&saved_gs, saved_gs_instances, &saved_gs_count);
    context->HSGetShader(&saved_hs, saved_hs_instances, &saved_hs_count);
    context->DSGetShader(&saved_ds, saved_ds_instances, &saved_ds_count);
    ID3D11Predicate* saved_predication = nullptr;
    BOOL saved_predication_value = FALSE;
    context->GetPredication(&saved_predication, &saved_predication_value);
    context->SetPredication(nullptr, FALSE);
    ID3D11InputLayout* saved_layout = nullptr;
    context->IAGetInputLayout(&saved_layout);
    D3D11_PRIMITIVE_TOPOLOGY saved_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    context->IAGetPrimitiveTopology(&saved_topology);
    ID3D11BlendState* saved_blend = nullptr;
    FLOAT saved_blend_factor[4] = {};
    UINT saved_sample_mask = 0;
    context->OMGetBlendState(&saved_blend, saved_blend_factor, &saved_sample_mask);
    ID3D11DepthStencilState* saved_depth = nullptr;
    UINT saved_stencil_ref = 0;
    context->OMGetDepthStencilState(&saved_depth, &saved_stencil_ref);
    ID3D11RasterizerState* saved_raster = nullptr;
    context->RSGetState(&saved_raster);
    UINT viewport_count = 16;
    D3D11_VIEWPORT saved_viewports[16] = {};
    context->RSGetViewports(&viewport_count, saved_viewports);
    UINT scissor_count = 16;
    D3D11_RECT saved_scissors[16] = {};
    context->RSGetScissorRects(&scissor_count, saved_scissors);
    ID3D11ShaderResourceView* saved_srv0 = nullptr;
    context->PSGetShaderResources(0, 1, &saved_srv0);

    const FLOAT clear[4] = {};
    // The target is already the sole bound RTV, so leave the OM render-target
    // and UAV bindings untouched. The depth test is disabled by the state
    // below, so the bound DSV cannot reject the fullscreen triangle.
    context->OMSetBlendState(blend, clear, 0xFFFFFFFFu);
    context->OMSetDepthStencilState(depth, 0);
    context->RSSetState(raster);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->PSSetShaderResources(0, 1, &srv);
    const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(width),
                                  static_cast<float>(height), 0.0f, 1.0f};
    context->RSSetViewports(1, &viewport);
    const D3D11_RECT scissor{0, 0, static_cast<LONG>(width),
                             static_cast<LONG>(height)};
    context->RSSetScissorRects(1, &scissor);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->draw != nullptr) {
        originals->draw(context, 3, 0);
    } else {
        context->Draw(3, 0);
    }
    context->Flush();
    const HRESULT removed = device->GetDeviceRemovedReason();
    const bool ok = SUCCEEDED(removed);
    if (!ok && error) {
        *error = "D3D11 device was removed during the color blit";
    }

    context->VSSetShader(saved_vs, saved_vs_instances, saved_vs_count);
    context->GSSetShader(saved_gs, saved_gs_instances, saved_gs_count);
    context->HSSetShader(saved_hs, saved_hs_instances, saved_hs_count);
    context->DSSetShader(saved_ds, saved_ds_instances, saved_ds_count);
    context->PSSetShader(saved_ps, saved_ps_instances, saved_ps_count);
    context->SetPredication(saved_predication, saved_predication_value);
    context->IASetInputLayout(saved_layout);
    context->IASetPrimitiveTopology(saved_topology);
    context->OMSetBlendState(saved_blend, saved_blend_factor, saved_sample_mask);
    context->OMSetDepthStencilState(saved_depth, saved_stencil_ref);
    context->RSSetState(saved_raster);
    context->PSSetShaderResources(0, 1, &saved_srv0);
    context->RSSetViewports(viewport_count,
                            viewport_count == 0 ? nullptr : saved_viewports);
    context->RSSetScissorRects(scissor_count,
                               scissor_count == 0 ? nullptr : saved_scissors);

    for (UINT i = 0; i < saved_vs_count; ++i) {
        if (saved_vs_instances[i] != nullptr) saved_vs_instances[i]->Release();
    }
    for (UINT i = 0; i < saved_ps_count; ++i) {
        if (saved_ps_instances[i] != nullptr) saved_ps_instances[i]->Release();
    }
    for (UINT i = 0; i < saved_gs_count; ++i) {
        if (saved_gs_instances[i] != nullptr) saved_gs_instances[i]->Release();
    }
    for (UINT i = 0; i < saved_hs_count; ++i) {
        if (saved_hs_instances[i] != nullptr) saved_hs_instances[i]->Release();
    }
    for (UINT i = 0; i < saved_ds_count; ++i) {
        if (saved_ds_instances[i] != nullptr) saved_ds_instances[i]->Release();
    }
    if (saved_vs != nullptr) saved_vs->Release();
    if (saved_ps != nullptr) saved_ps->Release();
    if (saved_gs != nullptr) saved_gs->Release();
    if (saved_hs != nullptr) saved_hs->Release();
    if (saved_ds != nullptr) saved_ds->Release();
    if (saved_predication != nullptr) saved_predication->Release();
    if (saved_layout != nullptr) saved_layout->Release();
    if (saved_blend != nullptr) saved_blend->Release();
    if (saved_depth != nullptr) saved_depth->Release();
    if (saved_raster != nullptr) saved_raster->Release();
    if (saved_srv0 != nullptr) saved_srv0->Release();
    srv->Release();
    raster->Release();
    depth->Release();
    blend->Release();
    vs->Release();
    ps->Release();
    return ok;
}

inline bool ResolveD3D11AdapterLuid(ID3D11Device* device, uint64_t* luid) {
    if (device == nullptr || luid == nullptr) return false;
    IDXGIDevice* dxgi_device = nullptr;
    IDXGIAdapter* adapter = nullptr;
    bool ok = false;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device))) &&
        dxgi_device != nullptr &&
        SUCCEEDED(dxgi_device->GetAdapter(&adapter)) && adapter != nullptr) {
        DXGI_ADAPTER_DESC desc{};
        if (SUCCEEDED(adapter->GetDesc(&desc))) {
            std::memcpy(luid, &desc.AdapterLuid, sizeof(*luid));
            ok = true;
        }
    }
    if (adapter != nullptr) adapter->Release();
    if (dxgi_device != nullptr) dxgi_device->Release();
    return ok;
}

inline bool PreparePostDrawReplacement(ReplacementCapture* state,
                                       ID3D11DeviceContext* context,
                                       PostDrawReplacement* post,
                                       std::string* error) {
    if (state == nullptr || context == nullptr || post == nullptr) return false;
    // The capture is preloaded asynchronously; never compare before its
    // expected checksum exists (the preload worker holds the mutex while it
    // loads, so this waits for it).
    if (!state->ok) {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->ok) {
            WriteDrawLine("postdraw-live-depth-reference=not-ready\n");
            return false;
        }
    }
    ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* depth_view = nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views,
                                &depth_view);
    if (depth_view != nullptr) depth_view->Release();
    ID3D11RenderTargetView* rtv = nullptr;
    UINT non_null = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (views[i] == nullptr) continue;
        if (non_null == 0) rtv = views[i];
        else views[i]->Release();
        ++non_null;
    }
    if (non_null != 1 || rtv == nullptr) {
        if (rtv != nullptr) rtv->Release();
        WriteDrawLine("postdraw-mrt-unsupported\n");
        return false;
    }
    D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
    rtv->GetDesc(&rtv_desc);
    if (static_cast<uint32_t>(rtv_desc.Format) != state->format) {
        rtv->Release();
        WriteDrawLine("postdraw-rtv-format-unsupported\n");
        return false;
    }
    ID3D11Resource* resource = nullptr;
    rtv->GetResource(&resource);
    ID3D11Texture2D* texture = nullptr;
    if (resource != nullptr) resource->QueryInterface(IID_PPV_ARGS(&texture));
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    const bool view_2d =
        rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D &&
        rtv_desc.Texture2D.MipSlice == 0;
    const bool view_2d_ms =
        rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DMS;
    if (texture == nullptr || device == nullptr || (!view_2d && !view_2d_ms)) {
        if (device != nullptr) device->Release();
        if (texture != nullptr) texture->Release();
        if (resource != nullptr) resource->Release();
        rtv->Release();
        WriteDrawLine("postdraw-target-unsupported\n");
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    const bool format_ok =
        desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
        desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
        desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    if (!format_ok || desc.Width != state->width || desc.Height != state->height ||
        desc.ArraySize != 1 || desc.MipLevels != 1 ||
        (desc.SampleDesc.Count != 1 && !LiveRenderAperturePreflightEnabled() &&
         !LiveRenderApertureSpriteEnabled())) {
        if (device != nullptr) device->Release();
        if (texture != nullptr) texture->Release();
        if (resource != nullptr) resource->Release();
        rtv->Release();
        WriteDrawLine("postdraw-target-unsupported\n");
        return false;
    }
    if (resource != nullptr) resource->Release();
    if (LiveRenderApertureSpriteEnabled()) {
        if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
            desc.SampleDesc.Count != 4) {
            if (device != nullptr) device->Release();
            if (texture != nullptr) texture->Release();
            rtv->Release();
            WriteDrawLine("aperture-sprite=target-unsupported\n");
            return false;
        }
        D3D11_TEXTURE2D_DESC sprite_desc = desc;
        sprite_desc.SampleDesc.Count = 1;
        sprite_desc.SampleDesc.Quality = 0;
        sprite_desc.MipLevels = 1;
        sprite_desc.ArraySize = 1;
        sprite_desc.Usage = D3D11_USAGE_DEFAULT;
        sprite_desc.BindFlags =
            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        sprite_desc.CPUAccessFlags = 0;
        sprite_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        ID3D11Texture2D* sprite_texture = nullptr;
        HRESULT sprite_hr =
            device->CreateTexture2D(&sprite_desc, nullptr, &sprite_texture);
        IDXGIResource* sprite_resource = nullptr;
        HANDLE sprite_handle = nullptr;
        if (SUCCEEDED(sprite_hr) && sprite_texture != nullptr &&
            SUCCEEDED(sprite_texture->QueryInterface(
                IID_PPV_ARGS(&sprite_resource))) &&
            sprite_resource != nullptr) {
            sprite_hr = sprite_resource->GetSharedHandle(&sprite_handle);
        }
        if (sprite_resource != nullptr) sprite_resource->Release();
        if (FAILED(sprite_hr) || sprite_texture == nullptr ||
            sprite_handle == nullptr) {
            if (sprite_texture != nullptr) sprite_texture->Release();
            device->Release();
            texture->Release();
            rtv->Release();
            char failure[128] = {};
            std::snprintf(failure, sizeof(failure),
                          "aperture-sprite=create-failed hr=0x%08X\n",
                          static_cast<unsigned>(sprite_hr));
            WriteDrawLine(failure);
            return false;
        }
        uint64_t sprite_luid = 0;
        if (!ResolveD3D11AdapterLuid(device, &sprite_luid)) {
            sprite_texture->Release();
            device->Release();
            texture->Release();
            rtv->Release();
            WriteDrawLine("aperture-sprite=adapter-luid-unavailable\n");
            return false;
        }
        post->device = device;
        post->target = texture;
        post->target_rtv = rtv;
        post->width = state->width;
        post->height = state->height;
        post->aperture_sprite = true;
        post->aperture_capture_dir = state->directory;
        post->aperture_luid = sprite_luid;
        post->aperture_has_luid = true;
        post->aperture_sprite_texture = sprite_texture;
        post->aperture_sprite_handle = sprite_handle;
        post->active = true;
        WriteDrawLine("aperture-sprite=prepared\n");
        return true;
    }
    post->device = device;
    post->target = texture;
    post->target_rtv = rtv;
    post->width = state->width;
    post->height = state->height;

    uint64_t adapter_luid = 0;
    const bool has_adapter_luid = ResolveD3D11AdapterLuid(device, &adapter_luid);
    if (!has_adapter_luid) {
        if (error) *error = "post-draw could not resolve the D3D adapter LUID";
        return false;
    }

    if (LiveRenderAperturePreflightEnabled()) {
        ID3D11RenderTargetView* preflight_rtv = nullptr;
        context->OMGetRenderTargets(1, &preflight_rtv, nullptr);
        ID3D11Resource* preflight_resource = nullptr;
        ID3D11Texture2D* preflight_texture = nullptr;
        D3D11_TEXTURE2D_DESC preflight_desc{};
        if (preflight_rtv != nullptr) {
            preflight_rtv->GetResource(&preflight_resource);
            if (preflight_resource != nullptr) {
                preflight_resource->QueryInterface(
                    IID_PPV_ARGS(&preflight_texture));
            }
            if (preflight_texture != nullptr) {
                preflight_texture->GetDesc(&preflight_desc);
            }
        }
        if (preflight_desc.SampleDesc.Count == 4 &&
            preflight_desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
            preflight_desc.Width > 0 && preflight_desc.Height > 0) {
            {
                char start_line[192] = {};
                std::snprintf(
                    start_line, sizeof(start_line),
                    "aperture-preflight=start width=%u height=%u format=%u "
                    "samples=%u replace_index=%u\n",
                    preflight_desc.Width, preflight_desc.Height,
                    static_cast<unsigned>(preflight_desc.Format),
                    preflight_desc.SampleDesc.Count, ReplacementIndex());
                WriteDrawLine(start_line);
            }
            {
                IDXGIDevice* diag_dxgi_device = nullptr;
                IDXGIAdapter* diag_dxgi_adapter = nullptr;
                if (SUCCEEDED(device->QueryInterface(
                        IID_PPV_ARGS(&diag_dxgi_device))) &&
                    diag_dxgi_device != nullptr &&
                    SUCCEEDED(diag_dxgi_device->GetAdapter(
                        &diag_dxgi_adapter)) &&
                    diag_dxgi_adapter != nullptr) {
                    DXGI_ADAPTER_DESC adapter_desc{};
                    if (SUCCEEDED(diag_dxgi_adapter->GetDesc(&adapter_desc))) {
                        char adapter_line[192] = {};
                        std::snprintf(
                            adapter_line, sizeof(adapter_line),
                            "aperture-preflight=adapter luid=%08x:%08x vendor=0x%04x "
                            "device=0x%04x\n",
                            adapter_desc.AdapterLuid.HighPart,
                            adapter_desc.AdapterLuid.LowPart,
                            adapter_desc.VendorId, adapter_desc.DeviceId);
                        WriteDrawLine(adapter_line);
                    }
                }
                if (diag_dxgi_adapter != nullptr) diag_dxgi_adapter->Release();
                if (diag_dxgi_device != nullptr) diag_dxgi_device->Release();
            }
            D3D11_TEXTURE2D_DESC resolve_desc = preflight_desc;
            resolve_desc.SampleDesc.Count = 1;
            resolve_desc.SampleDesc.Quality = 0;
            resolve_desc.MipLevels = 1;
            resolve_desc.ArraySize = 1;
            resolve_desc.Usage = D3D11_USAGE_DEFAULT;
            resolve_desc.BindFlags =
                D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            resolve_desc.CPUAccessFlags = 0;
            resolve_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                                     D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
            ID3D11Texture2D* resolve_texture = nullptr;
            const char* nt_stage = "create-texture";
            HRESULT nt_hr =
                device->CreateTexture2D(&resolve_desc, nullptr, &resolve_texture);
            bool nt_resolved = false;
            bool nt_failure_logged = false;
            if (SUCCEEDED(nt_hr) && resolve_texture != nullptr) {
                nt_stage = "keyed-mutex";
                IDXGIKeyedMutex* resolve_mutex = nullptr;
                if (SUCCEEDED(resolve_texture->QueryInterface(
                        IID_PPV_ARGS(&resolve_mutex))) &&
                    resolve_mutex != nullptr) {
                    const HRESULT acquire = resolve_mutex->AcquireSync(0, 5000);
                    nt_hr = acquire;
                    if (acquire == S_OK || acquire == WAIT_ABANDONED) {
                        nt_stage = "resolve";
                        context->ResolveSubresource(
                            resolve_texture, 0, preflight_texture, 0,
                            preflight_desc.Format);
                        nt_hr = resolve_mutex->ReleaseSync(1);
                        nt_resolved = SUCCEEDED(nt_hr) &&
                                      WaitForD3D11Queue(context);
                    }
                    resolve_mutex->Release();
                } else {
                    nt_hr = E_NOINTERFACE;
                }
                if (!nt_resolved && SUCCEEDED(nt_hr)) nt_hr = E_FAIL;
                if (nt_resolved) {
                    nt_stage = "shared-handle";
                    IDXGIResource1* resolve_resource = nullptr;
                    HANDLE resolve_handle = nullptr;
                    if (SUCCEEDED(resolve_texture->QueryInterface(
                            IID_PPV_ARGS(&resolve_resource))) &&
                        resolve_resource != nullptr) {
                        nt_hr = resolve_resource->CreateSharedHandle(
                            nullptr,
                            DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                            nullptr, &resolve_handle);
                    } else {
                        nt_hr = E_NOINTERFACE;
                    }
                    if (SUCCEEDED(nt_hr) && resolve_handle != nullptr) {
                        char line[192] = {};
                        std::snprintf(
                            line, sizeof(line),
                            "aperture-preflight=resolved-nt width=%u height=%u "
                            "format=%u samples=4\n",
                            preflight_desc.Width, preflight_desc.Height,
                            static_cast<unsigned>(preflight_desc.Format));
                        WriteDrawLine(line);
                        CloseHandle(resolve_handle);
                    } else {
                        nt_resolved = false;
                    }
                    if (resolve_resource != nullptr) resolve_resource->Release();
                }
                if (!nt_resolved) {
                    char line[160] = {};
                    std::snprintf(line, sizeof(line),
                                  "aperture-preflight=nt-unavailable stage=%s "
                                  "hr=0x%08X\n",
                                  nt_stage, static_cast<unsigned>(nt_hr));
                    WriteDrawLine(line);
                    nt_failure_logged = true;
                }
                if (resolve_texture != nullptr) resolve_texture->Release();
                resolve_texture = nullptr;
            }
            if (!nt_resolved && !nt_failure_logged) {
                char line[160] = {};
                std::snprintf(line, sizeof(line),
                              "aperture-preflight=nt-unavailable stage=%s "
                              "hr=0x%08X\n",
                              nt_stage, static_cast<unsigned>(nt_hr));
                WriteDrawLine(line);
            }
            if (!nt_resolved) {
                const char* legacy_stage = "create-texture";
                HRESULT legacy_hr = E_FAIL;
                bool legacy_resolved = false;
                for (const DXGI_FORMAT legacy_format :
                     {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                      DXGI_FORMAT_R8G8B8A8_UNORM}) {
                    D3D11_TEXTURE2D_DESC legacy_desc = resolve_desc;
                    legacy_desc.Format = legacy_format;
                    legacy_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
                    ID3D11Texture2D* legacy_texture = nullptr;
                    legacy_stage = "create-texture";
                    legacy_hr = device->CreateTexture2D(
                        &legacy_desc, nullptr, &legacy_texture);
                    if (FAILED(legacy_hr) || legacy_texture == nullptr) continue;
                    legacy_stage = "resolve";
                    context->ResolveSubresource(legacy_texture, 0,
                                                preflight_texture, 0,
                                                legacy_format);
                    const bool legacy_synced = WaitForD3D11Queue(context);
                    IDXGIResource* legacy_resource = nullptr;
                    HANDLE legacy_handle = nullptr;
                    legacy_stage = "shared-handle";
                    if (legacy_synced &&
                        SUCCEEDED(legacy_texture->QueryInterface(
                            IID_PPV_ARGS(&legacy_resource))) &&
                        legacy_resource != nullptr) {
                        legacy_hr = legacy_resource->GetSharedHandle(
                            &legacy_handle);
                    } else {
                        legacy_hr = legacy_synced ? E_NOINTERFACE : E_FAIL;
                    }
                    if (SUCCEEDED(legacy_hr) && legacy_handle != nullptr) {
                        char success[192] = {};
                        std::snprintf(
                            success, sizeof(success),
                            "aperture-preflight=resolved-legacy width=%u height=%u "
                            "format=%u samples=4\n",
                            preflight_desc.Width, preflight_desc.Height,
                            static_cast<unsigned>(legacy_format));
                        WriteDrawLine(success);
                        legacy_resolved = true;

                        // Read the resolved D3D11 texture back and compare its
                        // four-word checksum with the Vulkan import. This
                        // validates the shared handle contents, not just that
                        // CreateTexture2D/ResolveSubresource were called.
                        D3D11_TEXTURE2D_DESC readback_desc = preflight_desc;
                        readback_desc.Format = legacy_format;
                        readback_desc.SampleDesc.Count = 1;
                        readback_desc.SampleDesc.Quality = 0;
                        readback_desc.MipLevels = 1;
                        readback_desc.ArraySize = 1;
                        readback_desc.Usage = D3D11_USAGE_STAGING;
                        readback_desc.BindFlags = 0;
                        readback_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                        readback_desc.MiscFlags = 0;
                        ID3D11Texture2D* readback_texture = nullptr;
                        const HRESULT readback_create = device->CreateTexture2D(
                            &readback_desc, nullptr, &readback_texture);
                        if (SUCCEEDED(readback_create) &&
                            readback_texture != nullptr) {
                            context->CopyResource(readback_texture, legacy_texture);
                            context->Flush();
                            D3D11_MAPPED_SUBRESOURCE readback_mapped{};
                            if (SUCCEEDED(context->Map(readback_texture, 0,
                                                       D3D11_MAP_READ, 0,
                                                       &readback_mapped))) {
                                const size_t row_bytes =
                                    static_cast<size_t>(preflight_desc.Width) * 4;
                                std::vector<uint8_t> pixels(
                                    row_bytes * preflight_desc.Height);
                                for (UINT y = 0; y < preflight_desc.Height; ++y) {
                                    const auto* row =
                                        static_cast<const uint8_t*>(
                                            readback_mapped.pData) +
                                        static_cast<size_t>(y) *
                                            readback_mapped.RowPitch;
                                    std::memcpy(
                                        pixels.data() + static_cast<size_t>(y) *
                                                            row_bytes,
                                        row, row_bytes);
                                }
                                context->Unmap(readback_texture, 0);
                                const GpuChecksum expected =
                                    ComputeGpuChecksum(pixels.data(),
                                                       pixels.size());
                                LiveRendererState& live = LiveRenderer();
                                std::string helper_error;
                                const bool helper_ready =
                                    EnsureLiveRendererLoaded(live, &helper_error) &&
                                    live.abi_version >= 10 &&
                                    live.probe_color_kmt != nullptr;
                                if (helper_ready) {
                                    unsigned actual[4] = {};
                                    char helper_message[512] = {};
                                    const int helper_ok = live.probe_color_kmt(
                                        legacy_handle, preflight_desc.Width,
                                        preflight_desc.Height,
                                        static_cast<unsigned>(legacy_format),
                                        adapter_luid,
                                        has_adapter_luid ? 1 : 0, actual,
                                        helper_message, sizeof(helper_message));
                                    if (helper_ok != 0) {
                                        const bool match =
                                            std::memcmp(actual, expected.values,
                                                        sizeof(actual)) == 0;
                                        char match_line[256] = {};
                                        std::snprintf(
                                            match_line, sizeof(match_line),
                                            "aperture-preflight=vulkan-import "
                                            "match=%d expected=%08x,%08x,%08x,"
                                            "%08x actual=%08x,%08x,%08x,%08x\n",
                                            match ? 1 : 0, expected.values[0],
                                            expected.values[1], expected.values[2],
                                            expected.values[3], actual[0], actual[1],
                                            actual[2], actual[3]);
                                        WriteDrawLine(match_line);
                                    } else {
                                        char failure[768] = {};
                                        std::snprintf(
                                            failure, sizeof(failure),
                                            "aperture-preflight=vulkan-import "
                                            "failed=%.512s\n",
                                            helper_message[0] != '\0'
                                                ? helper_message
                                                : "unknown helper error");
                                        WriteDrawLine(failure);
                                    }
                                } else {
                                    char unavailable[512] = {};
                                    std::snprintf(
                                        unavailable, sizeof(unavailable),
                                        "aperture-preflight=vulkan-import "
                                        "unavailable=%.450s\n",
                                        helper_error.empty()
                                            ? "ABI 10 color probe export missing"
                                            : helper_error.c_str());
                                    WriteDrawLine(unavailable);
                                }
                            } else {
                                WriteDrawLine(
                                    "aperture-preflight=d3d11-readback "
                                    "failed=map\n");
                            }
                            readback_texture->Release();
                        } else {
                            char failure[160] = {};
                            std::snprintf(failure, sizeof(failure),
                                          "aperture-preflight=d3d11-readback "
                                          "failed=create hr=0x%08X\n",
                                          static_cast<unsigned>(readback_create));
                            WriteDrawLine(failure);
                        }
                    }
                    if (legacy_resource != nullptr) legacy_resource->Release();
                    legacy_texture->Release();
                    if (legacy_resolved) break;
                }
                if (!legacy_resolved) {
                    char failure[160] = {};
                    std::snprintf(failure, sizeof(failure),
                                  "aperture-preflight=create-failed stage=%s "
                                  "hr=0x%08X\n",
                                  legacy_stage,
                                  static_cast<unsigned>(legacy_hr));
                    WriteDrawLine(failure);
                }
            }
        } else {
            char line[160] = {};
            std::snprintf(line, sizeof(line),
                          "aperture-preflight=skipped width=%u height=%u format=%u samples=%u\n",
                          preflight_desc.Width, preflight_desc.Height,
                          static_cast<unsigned>(preflight_desc.Format),
                          preflight_desc.SampleDesc.Count);
            WriteDrawLine(line);
        }
        if (preflight_texture != nullptr) preflight_texture->Release();
        if (preflight_resource != nullptr) preflight_resource->Release();
        if (preflight_rtv != nullptr) preflight_rtv->Release();
        if (error) *error = "aperture preflight only";
        return false;
    }

    const bool depth_shader_pair =
        state->vs_hash == 0x9d5a11256c26965aull &&
        state->ps_hash == 0xd8e97a3256713781ull;
    if (LiveRenderLiveDepthPreflightEnabled() && depth_shader_pair) {
        ID3D11DepthStencilView* preflight_depth_view = nullptr;
        context->OMGetRenderTargets(0, nullptr, &preflight_depth_view);
        ID3D11Texture2D* depth_texture = nullptr;
        DXGI_FORMAT depth_format = DXGI_FORMAT_UNKNOWN;
        if (preflight_depth_view != nullptr) {
            D3D11_DEPTH_STENCIL_VIEW_DESC depth_view_desc{};
            preflight_depth_view->GetDesc(&depth_view_desc);
            depth_format = depth_view_desc.Format;
            ID3D11Resource* depth_resource = nullptr;
            preflight_depth_view->GetResource(&depth_resource);
            if (depth_resource != nullptr) {
                depth_resource->QueryInterface(IID_PPV_ARGS(&depth_texture));
                depth_resource->Release();
            }
            preflight_depth_view->Release();
        }
        LiveDepthTarget live_depth;
        const bool prepared = CreateSharedDepthTarget(
            device, context, depth_texture, depth_format, &live_depth);
        if (depth_texture != nullptr) depth_texture->Release();
        if (!prepared) {
            live_depth.Release();
            if (error) *error = "live depth preflight failed";
            return false;
        }
        char line[128] = {};
        std::snprintf(line, sizeof(line),
                      "postdraw-live-depth=prepared width=%u height=%u format=%u\n",
                      live_depth.width, live_depth.height, live_depth.format);
        WriteDrawLine(line);

        LiveRendererState& live = LiveRenderer();
        std::string helper_error;
        if (!EnsureLiveRendererLoaded(live, &helper_error) ||
            live.shared_flagged_live_depth == nullptr) {
            const std::string message =
                helper_error.empty() ? "live depth renderer export missing"
                                      : helper_error;
            WriteDrawLine(("postdraw-live-depth=helper-unavailable=" + message + "\n")
                              .c_str());
            if (error) *error = "live depth helper unavailable: " + message;
            live_depth.Release();
            return false;
        }

        ID3D11Texture2D* before_texture = nullptr;
        IDXGIResource1* before_resource = nullptr;
        IDXGIResource1* color_resource = nullptr;
        IDXGIResource1* flag_resource = nullptr;
        HANDLE before_handle = nullptr;
        HANDLE color_handle = nullptr;
        HANDLE flag_handle = nullptr;
        const auto create_shared = [&](DXGI_FORMAT format, UINT width,
                                       UINT height, UINT bind_flags,
                                       ID3D11Texture2D** texture,
                                       IDXGIResource1** resource,
                                       HANDLE* handle) {
            D3D11_TEXTURE2D_DESC texture_desc{};
            texture_desc.Width = width;
            texture_desc.Height = height;
            texture_desc.MipLevels = 1;
            texture_desc.ArraySize = 1;
            texture_desc.Format = format;
            texture_desc.SampleDesc.Count = 1;
            texture_desc.Usage = D3D11_USAGE_DEFAULT;
            texture_desc.BindFlags = bind_flags;
            texture_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                                     D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
            if (FAILED(device->CreateTexture2D(&texture_desc, nullptr, texture)) ||
                *texture == nullptr ||
                FAILED((*texture)->QueryInterface(IID_PPV_ARGS(resource))) ||
                *resource == nullptr ||
                FAILED((*resource)->CreateSharedHandle(
                    nullptr,
                    DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                    nullptr, handle)) ||
                *handle == nullptr) {
                return false;
            }
            return true;
        };
        bool shared_ok =
            create_shared(desc.Format, desc.Width, desc.Height,
                          D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                          &post->color, &color_resource, &color_handle) &&
            create_shared(desc.Format, desc.Width, desc.Height,
                          D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                          &before_texture, &before_resource, &before_handle) &&
            create_shared(DXGI_FORMAT_R8_UINT, 1, 1, D3D11_BIND_SHADER_RESOURCE,
                          &post->flag, &flag_resource, &flag_handle);
        bool before_ok = false;
        if (shared_ok) {
            IDXGIKeyedMutex* before_mutex = nullptr;
            if (SUCCEEDED(before_texture->QueryInterface(
                    IID_PPV_ARGS(&before_mutex))) &&
                before_mutex != nullptr) {
                const HRESULT acquire = before_mutex->AcquireSync(0, 5000);
                if (acquire == S_OK || acquire == WAIT_ABANDONED) {
                    context->CopyResource(before_texture, post->target);
                    before_ok = SUCCEEDED(before_mutex->ReleaseSync(1));
                }
                before_mutex->Release();
            }
            if (before_ok) before_ok = WaitForD3D11Queue(context);
        }
        LiveDepthResourceBundle depth_bundle;
        bool depth_bundle_ready = false;
        UINT depth_strides[3] = {};
        if (shared_ok && before_ok && LiveRenderLiveDepthResourcesEnabled() &&
            live.abi_version >= 8 &&
            live.shared_flagged_live_depth_resources != nullptr) {
            ID3D11Buffer* vbs[3] = {};
            ID3D11Buffer* ib = nullptr;
            ID3D11Buffer* cbs[4] = {};
            UINT strides[3] = {};
            UINT vb_offsets[3] = {};
            DXGI_FORMAT ib_format = DXGI_FORMAT_UNKNOWN;
            UINT ib_offset = 0;
            context->IAGetVertexBuffers(0, 3, vbs, strides, vb_offsets);
            for (int i = 0; i < 3; ++i) depth_strides[i] = strides[i];
            context->IAGetIndexBuffer(&ib, &ib_format, &ib_offset);
            context->VSGetConstantBuffers(0, 4, cbs);
            D3D11_BUFFER_DESC vb_desc[3] = {};
            D3D11_BUFFER_DESC ib_desc{};
            D3D11_BUFFER_DESC cb_desc[4] = {};
            uint32_t vb_sizes[3] = {};
            uint32_t cb_sizes[4] = {};
            bool available = ib != nullptr && ib_format == DXGI_FORMAT_R16_UINT &&
                             ib_offset == 0;
            for (int i = 0; i < 3; ++i) {
                if (vbs[i] != nullptr) vbs[i]->GetDesc(&vb_desc[i]);
                vb_sizes[i] = vb_desc[i].ByteWidth;
                available = available && vbs[i] != nullptr &&
                            vb_offsets[i] == 0 && vb_sizes[i] > 0;
            }
            if (ib != nullptr) ib->GetDesc(&ib_desc);
            available = available && ib_desc.ByteWidth > 0;
            for (int i = 0; i < 4; ++i) {
                if (cbs[i] != nullptr) cbs[i]->GetDesc(&cb_desc[i]);
                cb_sizes[i] = cb_desc[i].ByteWidth;
                available = available && cbs[i] != nullptr && cb_sizes[i] > 0;
            }
            char input_line[320] = {};
            std::snprintf(
                input_line, sizeof(input_line),
                "postdraw-live-depth-resources=input vb0=%u/%u/%u vb1=%u/%u/%u vb2=%u/%u/%u ib=%u/%u/%u cb=%u/%u/%u/%u available=%u\n",
                vb_sizes[0], strides[0], vb_offsets[0], vb_sizes[1], strides[1],
                vb_offsets[1], vb_sizes[2], strides[2], vb_offsets[2],
                static_cast<unsigned>(ib_format), ib_desc.ByteWidth, ib_offset,
                cb_sizes[0], cb_sizes[1], cb_sizes[2], cb_sizes[3],
                available ? 1u : 0u);
            WriteDrawLine(input_line);
            wchar_t dump_text[8] = {};
            if (GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_DEPTH_DUMP",
                                        dump_text, 8) > 0) {
                static bool dumped = false;
                if (!dumped) {
                    wchar_t temp[MAX_PATH] = {};
                    if (GetTempPathW(MAX_PATH, temp) > 0) {
                        const std::wstring dir =
                            std::wstring(temp) + L"vultra-depth-live";
                        CreateDirectoryW(dir.c_str(), nullptr);
                        uint64_t bytes = 0;
                        CaptureBuffer(context, vbs[0], 0, dir + L"\\vb0.bin", &bytes);
                        CaptureBuffer(context, vbs[1], 0, dir + L"\\vb1.bin", &bytes);
                        CaptureBuffer(context, vbs[2], 0, dir + L"\\vb2.bin", &bytes);
                        CaptureBuffer(context, ib, 0, dir + L"\\ib.bin", &bytes);
                        for (int i = 0; i < 4; ++i) {
                            wchar_t name[32] = {};
                            std::swprintf(name, 32, L"\\cb%d.bin", i);
                            CaptureBuffer(context, cbs[i], 0, dir + name, &bytes);
                        }
                        WriteDrawLine("postdraw-live-depth-resources=dumped\n");
                        dumped = true;
                    }
                }
            }
            const bool poison = LiveRenderLiveResourcesPoisonEnabled();
            if (available &&
                PackLiveDepthResourcesIntoSharedTexture(
                    device, context, vbs, ib, cbs, vb_sizes, depth_strides,
                    ib_desc.ByteWidth, cb_sizes, poison, 0, 0, 1, &depth_bundle)) {
                depth_bundle_ready = true;
                char resource_line[128] = {};
                std::snprintf(resource_line, sizeof(resource_line),
                              "postdraw-live-depth-resources=prepared width=%u height=%u\n",
                              depth_bundle.width, depth_bundle.height);
                WriteDrawLine(resource_line);
            } else {
                WriteDrawLine("postdraw-live-depth-resources=fallback\n");
            }
            for (int i = 0; i < 3; ++i) {
                if (vbs[i] != nullptr) vbs[i]->Release();
            }
            if (ib != nullptr) ib->Release();
            for (int i = 0; i < 4; ++i) {
                if (cbs[i] != nullptr) cbs[i]->Release();
            }
        }
        if (shared_ok && before_ok && depth_bundle_ready &&
            LiveRenderDepthReferenceEnabled() &&
            live.shared_flagged_live_depth_reference != nullptr) {
            ID3D11Texture2D* reference_texture = nullptr;
            IDXGIResource1* reference_resource = nullptr;
            HANDLE reference_handle = nullptr;
            const auto release_resources = [&]() {
                if (color_resource != nullptr) {
                    color_resource->Release();
                    color_resource = nullptr;
                }
                if (flag_resource != nullptr) {
                    flag_resource->Release();
                    flag_resource = nullptr;
                }
                if (before_resource != nullptr) {
                    before_resource->Release();
                    before_resource = nullptr;
                }
                if (reference_resource != nullptr) {
                    reference_resource->Release();
                    reference_resource = nullptr;
                }
            };
            if (!create_shared(desc.Format, desc.Width, desc.Height,
                               D3D11_BIND_RENDER_TARGET |
                                   D3D11_BIND_SHADER_RESOURCE,
                               &reference_texture, &reference_resource,
                               &reference_handle)) {
                WriteDrawLine("postdraw-live-depth-reference=create-failed\n");
                if (reference_texture != nullptr) reference_texture->Release();
                if (reference_handle != nullptr) CloseHandle(reference_handle);
                release_resources();
                if (color_handle != nullptr) CloseHandle(color_handle);
                if (flag_handle != nullptr) CloseHandle(flag_handle);
                if (before_handle != nullptr) CloseHandle(before_handle);
                if (before_texture != nullptr) before_texture->Release();
                depth_bundle.Release();
                live_depth.Release();
                return false;
            }
            if (reference_resource != nullptr) {
                reference_resource->Release();
                reference_resource = nullptr;
            }
            post->depth_reference = true;
            post->depth_capture_dir = state->directory;
            post->depth_handle = live_depth.handle;
            if (live_depth.texture != nullptr) {
                live_depth.texture->AddRef();
                post->depth_texture = live_depth.texture;
            }
            post->depth_luid = adapter_luid;
            post->depth_format = state->format;
            post->depth_reference_fn = live.shared_flagged_live_depth_reference;
            post->color_handle = color_handle;
            color_handle = nullptr;
            post->flag_handle = flag_handle;
            flag_handle = nullptr;
            post->before_handle = before_handle;
            before_handle = nullptr;
            post->reference_handle = reference_handle;
            reference_handle = nullptr;
            post->before_texture = before_texture;
            before_texture = nullptr;
            post->reference_texture = reference_texture;
            post->depth_bundle = new LiveDepthResourceBundle(depth_bundle);
            depth_bundle.handle = nullptr;
            depth_bundle.texture = nullptr;
            depth_bundle.resource = nullptr;
            std::string post_error;
            if (!MakePostDrawObjects(device, post, DXGI_FORMAT(state->format),
                                     &post_error)) {
                WriteDrawLine(("postdraw-live-depth-reference=post-objects-failed=" +
                               post_error + "\n")
                                  .c_str());
                if (error) *error = post_error;
                release_resources();
                live_depth.Release();
                return false;
            }
            post->active = true;
            WriteDrawLine("postdraw-live-depth-reference=deferred\n");
            release_resources();
            live_depth.Release();
            return true;
        }
        int status = 0;
        char message[512] = {};
        if (shared_ok && before_ok) {
            vultra::translate::GpuChecksum expected = state->expected_gpu_checksum;
            if (LiveRenderPostDrawWrongEnabled()) {
                expected.values[0] ^= 1u;
                WriteDrawLine("postdraw-live-depth-expected=wrong\n");
            }
            if (depth_bundle_ready) {
                status = live.shared_flagged_live_depth_resources(
                    state->directory.c_str(), color_handle, flag_handle,
                    before_handle, live_depth.handle, depth_bundle.handle,
                    depth_bundle.width, depth_bundle.height, depth_bundle.vb_offset,
                    depth_bundle.vb_size, depth_strides, depth_bundle.ib_offset,
                    depth_bundle.ib_size, depth_bundle.cb_offset,
                    depth_bundle.cb_size, state->width, state->height,
                    state->format, adapter_luid, 1, expected.values, message,
                    sizeof(message));
                if (status == 0) {
                    InvalidateLiveDepthPackResources();
                    WriteDrawLine("postdraw-live-depth-resources=invalidated\n");
                }
            } else {
                status = live.shared_flagged_live_depth(
                    state->directory.c_str(), color_handle, flag_handle,
                    before_handle, live_depth.handle, state->width, state->height,
                    state->format, adapter_luid, 1, expected.values, message,
                    sizeof(message));
            }
        } else {
            std::snprintf(message, sizeof(message), "%s",
                          shared_ok ? "live depth before copy failed"
                                    : "live depth shared texture creation failed");
        }
        depth_bundle.Release();
        uint32_t flag = 0;
        if (status != 0) {
            D3D11_TEXTURE2D_DESC staging_desc{};
            staging_desc.Width = 1;
            staging_desc.Height = 1;
            staging_desc.MipLevels = 1;
            staging_desc.ArraySize = 1;
            staging_desc.Format = DXGI_FORMAT_R8_UINT;
            staging_desc.SampleDesc.Count = 1;
            staging_desc.Usage = D3D11_USAGE_STAGING;
            staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* staging = nullptr;
            IDXGIKeyedMutex* flag_mutex = nullptr;
            if (SUCCEEDED(device->CreateTexture2D(&staging_desc, nullptr,
                                                  &staging)) &&
                staging != nullptr &&
                SUCCEEDED(post->flag->QueryInterface(
                    IID_PPV_ARGS(&flag_mutex))) &&
                flag_mutex != nullptr) {
                const HRESULT acquire = flag_mutex->AcquireSync(1, 5000);
                if (acquire == S_OK || acquire == WAIT_ABANDONED) {
                    context->CopyResource(staging, post->flag);
                    flag_mutex->ReleaseSync(1);
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0,
                                               &mapped))) {
                        flag = *static_cast<const uint8_t*>(mapped.pData);
                        context->Unmap(staging, 0);
                    }
                }
                flag_mutex->Release();
            }
            if (staging != nullptr) staging->Release();
        }
        bool applied = false;
        if (status != 0) {
            std::string post_error;
            if (MakePostDrawObjects(device, post,
                                    static_cast<DXGI_FORMAT>(state->format),
                                    &post_error)) {
                post->active = true;
                applied = true;
            } else {
                std::snprintf(message, sizeof(message), "%s",
                              post_error.empty()
                                  ? "post-draw object creation failed"
                                  : post_error.c_str());
            }
        }
        if (applied) {
            std::snprintf(line, sizeof(line),
                          "postdraw-live-depth=applied flag=%u\n", flag);
            WriteDrawLine(line);
        } else {
            WriteDrawLine(("postdraw-live-depth=failed=" + std::string(message) + "\n")
                              .c_str());
            if (error) *error = "live depth render failed: " + std::string(message);
        }
        if (flag_handle != nullptr) CloseHandle(flag_handle);
        if (color_handle != nullptr) CloseHandle(color_handle);
        if (before_handle != nullptr) CloseHandle(before_handle);
        if (flag_resource != nullptr) flag_resource->Release();
        if (color_resource != nullptr) color_resource->Release();
        if (before_resource != nullptr) before_resource->Release();
        if (before_texture != nullptr) before_texture->Release();
        live_depth.Release();
        return applied;
    }

    D3D11_TEXTURE2D_DESC shared_desc = desc;
    shared_desc.Format = desc.Format;
    shared_desc.MipLevels = 1;
    shared_desc.ArraySize = 1;
    shared_desc.Usage = D3D11_USAGE_DEFAULT;
    shared_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    shared_desc.CPUAccessFlags = 0;
    shared_desc.MiscFlags =
        D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    if (FAILED(device->CreateTexture2D(&shared_desc, nullptr, &post->color)) ||
        post->color == nullptr) {
        if (error) *error = "post-draw color texture creation failed";
        return false;
    }
    D3D11_TEXTURE2D_DESC flag_desc{};
    flag_desc.Width = 1;
    flag_desc.Height = 1;
    flag_desc.MipLevels = 1;
    flag_desc.ArraySize = 1;
    flag_desc.Format = DXGI_FORMAT_R8_UINT;
    flag_desc.SampleDesc.Count = 1;
    flag_desc.Usage = D3D11_USAGE_DEFAULT;
    flag_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    flag_desc.MiscFlags =
        D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    if (FAILED(device->CreateTexture2D(&flag_desc, nullptr, &post->flag)) ||
        post->flag == nullptr) {
        if (error) *error = "post-draw flag texture creation failed";
        return false;
    }
    IDXGIResource1* color_resource = nullptr;
    IDXGIResource1* flag_resource = nullptr;
    HANDLE color_handle = nullptr;
    HANDLE flag_handle = nullptr;
    bool handles_ok =
        SUCCEEDED(post->color->QueryInterface(IID_PPV_ARGS(&color_resource))) &&
        color_resource != nullptr &&
        SUCCEEDED(post->flag->QueryInterface(IID_PPV_ARGS(&flag_resource))) &&
        flag_resource != nullptr &&
        SUCCEEDED(color_resource->CreateSharedHandle(
            nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
            nullptr, &color_handle)) &&
        color_handle != nullptr &&
        SUCCEEDED(flag_resource->CreateSharedHandle(
            nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
            nullptr, &flag_handle)) &&
        flag_handle != nullptr;
    if (!handles_ok) {
        if (error) *error = "post-draw shared handle creation failed";
        if (color_handle != nullptr) CloseHandle(color_handle);
        if (flag_handle != nullptr) CloseHandle(flag_handle);
        if (color_resource != nullptr) color_resource->Release();
        if (flag_resource != nullptr) flag_resource->Release();
        return false;
    }
    LiveRendererState& live = LiveRenderer();
    bool helper_ok = false;
    vultra::translate::GpuChecksum expected = state->expected_gpu_checksum;
    if (LiveRenderPostDrawWrongEnabled()) {
        expected.values[0] ^= 1u;
        WriteDrawLine("postdraw-expected=wrong\n");
    }

    ID3D11Texture2D* before_texture = nullptr;
    IDXGIResource1* before_resource = nullptr;
    HANDLE before_handle = nullptr;
    const bool live_before_requested = LiveRenderLiveBeforeEnabled();
    if (live_before_requested) {
        D3D11_TEXTURE2D_DESC before_desc = desc;
        before_desc.MipLevels = 1;
        before_desc.ArraySize = 1;
        before_desc.Usage = D3D11_USAGE_DEFAULT;
        before_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        before_desc.CPUAccessFlags = 0;
        before_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                                D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        bool before_copied = false;
        if (FAILED(device->CreateTexture2D(&before_desc, nullptr, &before_texture)) ||
            before_texture == nullptr) {
            WriteDrawLine("postdraw-live-before-create-failed\n");
        } else {
            IDXGIKeyedMutex* before_mutex = nullptr;
            if (SUCCEEDED(before_texture->QueryInterface(
                    IID_PPV_ARGS(&before_mutex))) &&
                before_mutex != nullptr) {
                const HRESULT acquire = before_mutex->AcquireSync(0, 5000);
                if (acquire == S_OK || acquire == WAIT_ABANDONED) {
                    context->CopyResource(before_texture, post->target);
                    if (FAILED(before_mutex->ReleaseSync(1))) {
                        WriteDrawLine("postdraw-live-before-release-failed\n");
                    } else {
                        before_copied = true;
                    }
                } else {
                    WriteDrawLine("postdraw-live-before-acquire-failed\n");
                }
                before_mutex->Release();
            } else {
                WriteDrawLine("postdraw-live-before-mutex-missing\n");
            }
            if (before_copied && !WaitForD3D11Queue(context)) {
                before_copied = false;
                WriteDrawLine("postdraw-live-before-copy-failed\n");
            }
        }
        if (before_copied) {
            if (FAILED(before_texture->QueryInterface(
                    IID_PPV_ARGS(&before_resource))) ||
                before_resource == nullptr ||
                FAILED(before_resource->CreateSharedHandle(
                    nullptr,
                    DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                    nullptr, &before_handle)) ||
                before_handle == nullptr) {
                WriteDrawLine("postdraw-live-before-handle-failed\n");
            }
        }
    }

    LiveResourceBundle live_bundle;
    bool live_resources_ready = false;
    bool live_resources_consumed = false;
    if (LiveRenderLiveResourcesEnabled()) {
        bool abi6_ready = false;
        {
            std::lock_guard<std::mutex> lock(live.mutex);
            std::string load_error;
            abi6_ready = EnsureLiveRendererLoaded(live, &load_error) &&
                         live.abi_version >= 6 &&
                         live.shared_flagged_live_resources != nullptr;
        }
        if (!abi6_ready) {
            WriteDrawLine("postdraw-live-resources=abi-unavailable\n");
        } else if (!live_before_requested || before_handle == nullptr) {
            WriteDrawLine("postdraw-live-resources=live-before-unavailable\n");
        } else {
            ID3D11Buffer* vb = nullptr;
            ID3D11Buffer* ib = nullptr;
            ID3D11Buffer* cbs[3] = {};
            UINT stride = 0;
            UINT vb_offset = 0;
            DXGI_FORMAT ib_format = DXGI_FORMAT_UNKNOWN;
            UINT ib_offset = 0;
            context->IAGetVertexBuffers(0, 1, &vb, &stride, &vb_offset);
            context->IAGetIndexBuffer(&ib, &ib_format, &ib_offset);
            context->VSGetConstantBuffers(0, 3, cbs);
            D3D11_BUFFER_DESC vb_desc{};
            D3D11_BUFFER_DESC ib_desc{};
            D3D11_BUFFER_DESC cb_desc[3] = {};
            if (vb != nullptr) vb->GetDesc(&vb_desc);
            if (ib != nullptr) ib->GetDesc(&ib_desc);
            for (int i = 0; i < 3; ++i) {
                if (cbs[i] != nullptr) cbs[i]->GetDesc(&cb_desc[i]);
            }
            const bool ia_matches =
                state->ia_metadata && stride == state->stride &&
                vb_offset == state->vb_offset &&
                static_cast<uint32_t>(ib_format) == state->ib_format &&
                ib_offset == state->ib_offset && vb_offset == 0 &&
                ib_offset == 0;
            if (vb == nullptr || ib == nullptr || cbs[0] == nullptr ||
                cbs[1] == nullptr || cbs[2] == nullptr ||
                vb_desc.ByteWidth == 0 || ib_desc.ByteWidth == 0 ||
                cb_desc[0].ByteWidth == 0 || cb_desc[1].ByteWidth == 0 ||
                cb_desc[2].ByteWidth == 0) {
                WriteDrawLine("postdraw-live-resources=unavailable\n");
            } else if (!ia_matches) {
                WriteDrawLine("postdraw-live-resources=ia-mismatch\n");
            } else {
                const bool poison = LiveRenderLiveResourcesPoisonEnabled();
                bool cache_ok = PackLiveResourcesIntoSharedTexture(
                    device, context, vb, ib, cbs, vb_desc.ByteWidth,
                    ib_desc.ByteWidth, cb_desc[0].ByteWidth,
                    cb_desc[1].ByteWidth, cb_desc[2].ByteWidth, poison, 0, 0, 1,
                    &live_bundle);
                if (cache_ok && LiveRenderLiveResourcesCacheSelfTestEnabled()) {
                    // Simulate the helper's key handshake so the second pack
                    // uses the normal producer acquire-0/release-1 protocol.
                    bool key_handoff = false;
                    if (live_bundle.texture != nullptr) {
                        IDXGIKeyedMutex* fake_consumer = nullptr;
                        if (SUCCEEDED(live_bundle.texture->QueryInterface(
                                IID_PPV_ARGS(&fake_consumer))) &&
                            fake_consumer != nullptr) {
                            const HRESULT acq = fake_consumer->AcquireSync(1, 5000);
                            key_handoff = acq == S_OK || acq == WAIT_ABANDONED;
                            if (key_handoff) {
                                key_handoff =
                                    SUCCEEDED(fake_consumer->ReleaseSync(0));
                            }
                            fake_consumer->Release();
                        }
                    }
                    if (key_handoff) {
                        WriteDrawLine(
                            "postdraw-live-resources=selftest-key-handoff\n");
                    }
                    const bool poison_second =
                        LiveRenderLiveResourcesCacheSelfTestPoisonSecondEnabled();
                    LiveResourceBundle second;
                    if (key_handoff &&
                        PackLiveResourcesIntoSharedTexture(
                            device, context, vb, ib, cbs, vb_desc.ByteWidth,
                            ib_desc.ByteWidth, cb_desc[0].ByteWidth,
                            cb_desc[1].ByteWidth, cb_desc[2].ByteWidth,
                            poison || poison_second, 0, 0, 1, &second)) {
                        live_bundle.Release();
                        live_bundle = second;
                        WriteDrawLine("postdraw-live-resources=selftest\n");
                        if (poison_second) {
                            WriteDrawLine(
                                "postdraw-live-resources=selftest-poison-second\n");
                        }
                    } else {
                        cache_ok = false;
                        WriteDrawLine(
                            "postdraw-live-resources=selftest-failed\n");
                    }
                }
                if (cache_ok) {
                    live_resources_ready = true;
                    WriteDrawLine("postdraw-live-resources=prepared\n");
                }
            }
            if (vb != nullptr) vb->Release();
            if (ib != nullptr) ib->Release();
            for (int i = 0; i < 3; ++i) {
                if (cbs[i] != nullptr) cbs[i]->Release();
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(live.mutex);
        if (EnsureLiveRendererLoaded(live, error) && live.abi_version >= 4 &&
            live.shared_flagged != nullptr) {
            char message[512] = {};
            int status = 0;
            if (live_resources_ready && live_before_requested &&
                before_handle != nullptr && live.abi_version >= 6 &&
                live.shared_flagged_live_resources != nullptr) {
                live_resources_consumed = true;
                status = live.shared_flagged_live_resources(
                    state->directory.c_str(), color_handle, flag_handle,
                    before_handle, live_bundle.handle, live_bundle.width,
                    live_bundle.height, live_bundle.vb_offset, live_bundle.vb_size,
                    live_bundle.ib_offset, live_bundle.ib_size,
                    live_bundle.cb0_offset, live_bundle.cb0_size,
                    live_bundle.cb1_offset, live_bundle.cb1_size,
                    live_bundle.cb2_offset, live_bundle.cb2_size, state->width,
                    state->height, state->format, adapter_luid, 1, 1,
                    expected.values, message, sizeof(message));
                if (status != 0) {
                    WriteDrawLine("postdraw-live-before=applied\n");
                    WriteDrawLine("postdraw-live-resources=applied\n");
                } else {
                    WriteDrawLine("postdraw-live-resources=failed\n");
                    InvalidateLivePackResources();
                    WriteDrawLine("postdraw-live-resources=invalidated\n");
                }
            } else if (live_before_requested && before_handle != nullptr &&
                       live.abi_version >= 5 &&
                       live.shared_flagged_live_before != nullptr) {
                status = live.shared_flagged_live_before(
                    state->directory.c_str(), color_handle, flag_handle,
                    before_handle, state->width, state->height, state->format,
                    adapter_luid, 1, 1, expected.values, message, sizeof(message));
                if (status != 0) {
                    WriteDrawLine("postdraw-live-before=applied\n");
                } else {
                    WriteDrawLine("postdraw-live-before=failed\n");
                }
            } else {
                status = live.shared_flagged(
                    state->directory.c_str(), color_handle, flag_handle,
                    state->width, state->height, state->format, adapter_luid, 1, 1,
                    expected.values, message, sizeof(message));
                if (live_before_requested) {
                    WriteDrawLine("postdraw-live-before=unavailable\n");
                }
            }
            if (status != 0) {
                helper_ok = VerifyExternalLiveRender(live, error);
                if (helper_ok) WriteDrawLine("postdraw-prepared\n");
            } else {
                if (error) {
                    *error = message[0] != '\0' ? message
                                                : "flagged helper render failed";
                }
            }
        } else if (error && error->empty()) {
            *error = "post-draw requires ABI 4 VultraLiveRenderSharedFlagged";
        }
    }
    if (live_resources_ready && !live_resources_consumed) {
        InvalidateLivePackResources();
        WriteDrawLine("postdraw-live-resources=invalidated\n");
    }
    if (before_handle != nullptr) CloseHandle(before_handle);
    if (before_resource != nullptr) before_resource->Release();
    if (before_texture != nullptr) before_texture->Release();
    live_bundle.Release();
    CloseHandle(color_handle);
    CloseHandle(flag_handle);
    color_resource->Release();
    flag_resource->Release();
    if (!helper_ok) {
        WriteDrawLine("postdraw-prepare-failed\n");
        return false;
    }
    if (!MakePostDrawObjects(device, post,
                             rtv_desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                                 ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                                 : DXGI_FORMAT_R8G8B8A8_UNORM,
                             error)) {
        WriteDrawLine("postdraw-prepare-failed\n");
        return false;
    }
    post->active = true;
    return true;
}

inline bool ReadPostDrawFlag(ID3D11DeviceContext* context,
                             PostDrawReplacement* post, uint32_t* value) {
    if (context == nullptr || post == nullptr || post->flag == nullptr ||
        post->device == nullptr || value == nullptr) {
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    post->flag->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(post->device->CreateTexture2D(&desc, nullptr, &staging)) ||
        staging == nullptr) {
        return false;
    }
    context->CopyResource(staging, post->flag);
    context->Flush();
    D3D11_MAPPED_SUBRESOURCE mapped{};
    bool ok = SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
    if (ok) {
        *value = *static_cast<const uint8_t*>(mapped.pData);
        context->Unmap(staging, 0);
    }
    staging->Release();
    return ok;
}

inline void CapturePostDrawTarget(ID3D11DeviceContext* context,
                                  PostDrawReplacement* post) {
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH || context == nullptr || post == nullptr ||
        post->target == nullptr) {
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    post->target->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(post->device->CreateTexture2D(&desc, nullptr, &staging)) ||
        staging == nullptr) {
        WriteDrawLine("postdraw-capture-failed\n");
        return;
    }
    context->CopyResource(staging, post->target);
    context->Flush();
    D3D11_MAPPED_SUBRESOURCE mapped{};
    bool ok = SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
    if (ok) {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) {
            ok = false;
        } else {
            for (uint32_t y = 0; y < desc.Height; ++y) {
                const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                                  static_cast<size_t>(y) * mapped.RowPitch;
                file.write(reinterpret_cast<const char*>(row),
                           static_cast<std::streamsize>(desc.Width) * 4);
            }
            ok = file.good();
        }
        context->Unmap(staging, 0);
    }
    staging->Release();
    WriteDrawLine(ok ? "postdraw-captured\n" : "postdraw-capture-failed\n");
}

inline void ApplyApertureSpriteReplacement(ID3D11DeviceContext* context,
                                           PostDrawReplacement* post) {
    if (context == nullptr || post == nullptr || post->device == nullptr ||
        post->target == nullptr || post->target_rtv == nullptr ||
        post->aperture_sprite_texture == nullptr ||
        post->aperture_sprite_handle == nullptr) {
        if (post != nullptr) post->Release();
        return;
    }
    ID3D11Device* device = post->device;
    if (!post->aperture_has_luid) {
        WriteDrawLine("aperture-sprite=adapter-luid-unavailable\n");
        post->Release();
        return;
    }
    const uint64_t adapter_luid = post->aperture_luid;

    D3D11_TEXTURE2D_DESC target_desc{};
    post->target->GetDesc(&target_desc);
    D3D11_TEXTURE2D_DESC reference_desc = target_desc;
    reference_desc.SampleDesc.Count = 1;
    reference_desc.SampleDesc.Quality = 0;
    reference_desc.Usage = D3D11_USAGE_DEFAULT;
    reference_desc.BindFlags =
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    reference_desc.CPUAccessFlags = 0;
    reference_desc.MiscFlags = 0;
    ID3D11Texture2D* reference_texture = nullptr;
    const HRESULT reference_hr =
        device->CreateTexture2D(&reference_desc, nullptr, &reference_texture);
    if (FAILED(reference_hr) || reference_texture == nullptr) {
        char failure[128] = {};
        std::snprintf(failure, sizeof(failure),
                      "aperture-sprite=reference-create-failed hr=0x%08X\n",
                      static_cast<unsigned>(reference_hr));
        WriteDrawLine(failure);
        post->Release();
        return;
    }
    ID3D11Texture2D* post_texture = nullptr;
    const HRESULT post_hr =
        device->CreateTexture2D(&reference_desc, nullptr, &post_texture);
    if (FAILED(post_hr) || post_texture == nullptr) {
        char failure[128] = {};
        std::snprintf(failure, sizeof(failure),
                      "aperture-sprite=post-create-failed hr=0x%08X\n",
                      static_cast<unsigned>(post_hr));
        WriteDrawLine(failure);
        reference_texture->Release();
        post->Release();
        return;
    }
    ID3D11RenderTargetView* post_rtv = nullptr;
    const HRESULT post_rtv_hr =
        device->CreateRenderTargetView(post_texture, nullptr, &post_rtv);
    if (FAILED(post_rtv_hr) || post_rtv == nullptr) {
        char failure[128] = {};
        std::snprintf(failure, sizeof(failure),
                      "aperture-sprite=post-rtv-create-failed hr=0x%08X\n",
                      static_cast<unsigned>(post_rtv_hr));
        WriteDrawLine(failure);
        post_texture->Release();
        reference_texture->Release();
        post->Release();
        return;
    }
    const auto release_textures = [&]() {
        if (post_rtv != nullptr) {
            post_rtv->Release();
            post_rtv = nullptr;
        }
        if (post_texture != nullptr) {
            post_texture->Release();
            post_texture = nullptr;
        }
        if (reference_texture != nullptr) {
            reference_texture->Release();
            reference_texture = nullptr;
        }
    };
    context->ResolveSubresource(reference_texture, 0, post->target, 0,
                                target_desc.Format);
    const bool reference_synced = WaitForD3D11Queue(context);
    GpuChecksum reference_checksum;
    std::string readback_error;
    const bool reference_ok =
        reference_synced &&
        ReadColorTextureChecksum(device, context, reference_texture,
                                 target_desc.Format, post->width, post->height,
                                 &reference_checksum, &readback_error);
    if (!reference_ok) {
        WriteDrawLine(("aperture-sprite=reference-readback-failed=" +
                       readback_error + "\n")
                          .c_str());
        release_textures();
        post->Release();
        return;
    }

    LiveRendererState& live = LiveRenderer();
    std::string helper_error;
    const bool helper_ready =
        EnsureLiveRendererLoaded(live, &helper_error) &&
        live.abi_version >= 10 && live.aperture_sprite_to_kmt != nullptr;
    if (!helper_ready) {
        char line[512] = {};
        std::snprintf(line, sizeof(line),
                      "aperture-sprite=helper-unavailable=%.450s\n",
                      helper_error.empty() ? "ABI 10 sprite export missing"
                                           : helper_error.c_str());
        WriteDrawLine(line);
        release_textures();
        post->Release();
        return;
    }
    unsigned actual[4] = {};
    char helper_message[512] = {};
    const int helper_ok = live.aperture_sprite_to_kmt(
        post->aperture_capture_dir.c_str(), post->aperture_sprite_handle,
        post->width, post->height, static_cast<unsigned>(target_desc.Format),
        adapter_luid, 1, actual, helper_message, sizeof(helper_message));
    if (helper_ok == 0) {
        char line[768] = {};
        std::snprintf(line, sizeof(line), "aperture-sprite=render-failed=%.700s\n",
                      helper_message[0] != '\0' ? helper_message
                                                : "unknown helper error");
        WriteDrawLine(line);
        release_textures();
        post->Release();
        return;
    }
    GpuChecksum sprite_checksum;
    const bool sprite_ok =
        ReadColorTextureChecksum(device, context, post->aperture_sprite_texture,
                                 target_desc.Format, post->width, post->height,
                                 &sprite_checksum, &readback_error);
    if (!sprite_ok) {
        WriteDrawLine(("aperture-sprite=sprite-readback-failed=" +
                       readback_error + "\n")
                          .c_str());
        release_textures();
        post->Release();
        return;
    }
    const bool match = sprite_checksum == reference_checksum;
    char match_line[320] = {};
    std::snprintf(
        match_line, sizeof(match_line),
        "aperture-sprite=match=%d reference=%08x,%08x,%08x,%08x "
        "sprite=%08x,%08x,%08x,%08x\n",
        match ? 1 : 0, reference_checksum.values[0], reference_checksum.values[1],
        reference_checksum.values[2], reference_checksum.values[3],
        sprite_checksum.values[0], sprite_checksum.values[1],
        sprite_checksum.values[2], sprite_checksum.values[3]);
    WriteDrawLine(match_line);
    if (match) {
        const bool poison = LiveRenderApertureSpritePoisonEnabled();
        if (poison) {
            const float poison_color[4] = {1.0f, 0.0f, 1.0f, 1.0f};
            context->ClearRenderTargetView(post->target_rtv, poison_color);
            context->ResolveSubresource(post_texture, 0, post->target, 0,
                                        target_desc.Format);
            const bool poison_synced =
                WaitForD3D11Queue(context) &&
                SUCCEEDED(device->GetDeviceRemovedReason());
            GpuChecksum poison_checksum;
            std::string poison_error;
            const bool poison_ok =
                poison_synced &&
                ReadColorTextureChecksum(device, context, post_texture,
                                         target_desc.Format, post->width,
                                         post->height, &poison_checksum,
                                         &poison_error);
            if (!poison_ok) {
                WriteDrawLine(("aperture-sprite=poison-readback-failed=" +
                               poison_error + "\n")
                                  .c_str());
                release_textures();
                post->Release();
                return;
            }
            const bool poison_changed = poison_checksum != sprite_checksum;
            char poison_line[320] = {};
            std::snprintf(
                poison_line, sizeof(poison_line),
                "aperture-sprite=poison=1 changed=%d "
                "checksum=%08x,%08x,%08x,%08x\n",
                poison_changed ? 1 : 0, poison_checksum.values[0],
                poison_checksum.values[1], poison_checksum.values[2],
                poison_checksum.values[3]);
            WriteDrawLine(poison_line);
            if (!poison_changed) {
                WriteDrawLine("aperture-sprite=discarded-poison-ineffective\n");
                release_textures();
                post->Release();
                return;
            }
        }
        std::string blit_error;
        if (!BlitColorTextureToRtv(device, context, post->target_rtv,
                                   post->aperture_sprite_texture, post->width,
                                   post->height, &blit_error)) {
            WriteDrawLine(("aperture-sprite=blit-failed=" + blit_error + "\n").c_str());
        } else {
            // Pre-clear the verification target so a failed resolve cannot
            // silently leave the pre-blit content in place. The sentinel must
            // not share the sprite checksum, or a no-op resolve would look
            // like a successful overwrite.
            static const uint8_t kVerifyColors[][4] = {
                {255, 0, 255, 255}, {0, 255, 0, 255}, {0, 0, 255, 255},
                {255, 255, 0, 255}, {0, 255, 255, 255}, {255, 0, 0, 255},
                {0, 0, 0, 255},     {255, 255, 255, 255}};
            const uint8_t* verify_rgba = nullptr;
            GpuChecksum verify_checksum;
            for (const auto& candidate : kVerifyColors) {
                uint32_t word = 0;
                std::memcpy(&word, candidate, sizeof(word));
                const GpuChecksum candidate_checksum =
                    ComputeSolidColorGpuChecksum(
                        word, static_cast<size_t>(post->width) * post->height);
                if (candidate_checksum != sprite_checksum) {
                    verify_rgba = candidate;
                    verify_checksum = candidate_checksum;
                    break;
                }
            }
            if (verify_rgba == nullptr) {
                WriteDrawLine(
                    "aperture-sprite=discarded-verify-sentinel-ambiguous\n");
                release_textures();
                post->Release();
                return;
            }
            const float verify_clear[4] = {
                verify_rgba[0] / 255.0f, verify_rgba[1] / 255.0f,
                verify_rgba[2] / 255.0f, verify_rgba[3] / 255.0f};
            context->ClearRenderTargetView(post_rtv, verify_clear);
            context->ResolveSubresource(post_texture, 0, post->target, 0,
                                        target_desc.Format);
            const bool post_synced =
                WaitForD3D11Queue(context) &&
                SUCCEEDED(device->GetDeviceRemovedReason());
            GpuChecksum post_checksum;
            std::string post_error;
            const bool post_ok =
                post_synced &&
                ReadColorTextureChecksum(device, context, post_texture,
                                         target_desc.Format, post->width,
                                         post->height, &post_checksum,
                                         &post_error);
            if (!post_ok) {
                WriteDrawLine(("aperture-sprite=post-blit-readback-failed=" +
                               post_error + "\n")
                                  .c_str());
            } else {
                const bool post_match =
                    post_checksum == sprite_checksum &&
                    post_checksum != verify_checksum;
                char post_line[448] = {};
                std::snprintf(
                    post_line, sizeof(post_line),
                    "aperture-sprite=post-blit-match=%d poison=%d "
                    "reference=%08x,%08x,%08x,%08x "
                    "sprite=%08x,%08x,%08x,%08x "
                    "post=%08x,%08x,%08x,%08x\n",
                    post_match ? 1 : 0, poison ? 1 : 0,
                    reference_checksum.values[0], reference_checksum.values[1],
                    reference_checksum.values[2], reference_checksum.values[3],
                    sprite_checksum.values[0], sprite_checksum.values[1],
                    sprite_checksum.values[2], sprite_checksum.values[3],
                    post_checksum.values[0], post_checksum.values[1],
                    post_checksum.values[2], post_checksum.values[3]);
                WriteDrawLine(post_line);
                WriteDrawLine(post_match ? "aperture-sprite=replaced\n"
                                         : "aperture-sprite=post-blit-mismatch\n");
            }
        }
    } else {
        WriteDrawLine("aperture-sprite=discarded-mismatch\n");
    }
    release_textures();
    post->Release();
}

inline void ApplyPostDrawReplacement(ID3D11DeviceContext* context,
                                     PostDrawReplacement* post) {
    if (context == nullptr || post == nullptr || !post->active) return;
    if (post->aperture_sprite) {
        ApplyApertureSpriteReplacement(context, post);
        return;
    }
    if (post->depth_reference && post->depth_reference_fn != nullptr &&
        post->depth_bundle != nullptr) {
        if (post->reference_texture == nullptr || post->target == nullptr) {
            WriteDrawLine("postdraw-live-depth-reference=missing-texture\n");
            post->Release();
            return;
        }
        bool reference_ok = false;
        IDXGIKeyedMutex* reference_mutex = nullptr;
        if (SUCCEEDED(post->reference_texture->QueryInterface(
                IID_PPV_ARGS(&reference_mutex))) &&
            reference_mutex != nullptr) {
            const HRESULT acquire = reference_mutex->AcquireSync(0, 5000);
            if (acquire == S_OK || acquire == WAIT_ABANDONED) {
                context->CopyResource(post->reference_texture, post->target);
                reference_ok = SUCCEEDED(reference_mutex->ReleaseSync(1));
            }
            reference_mutex->Release();
        }
        if (reference_ok) reference_ok = WaitForD3D11Queue(context);
        if (!reference_ok) {
            WriteDrawLine("postdraw-live-depth-reference=copy-failed\n");
            post->Release();
            return;
        }
        char message[512] = {};
        const int status = post->depth_reference_fn(
            post->depth_capture_dir.c_str(), post->color_handle,
            post->flag_handle, post->before_handle, post->depth_handle,
            post->reference_handle, post->depth_bundle->handle,
            post->depth_bundle->width, post->depth_bundle->height,
            post->depth_bundle->vb_offset, post->depth_bundle->vb_size,
            post->depth_bundle->vb_stride, post->depth_bundle->ib_offset,
            post->depth_bundle->ib_size, post->depth_bundle->cb_offset,
            post->depth_bundle->cb_size, post->width, post->height,
            post->depth_format, post->depth_luid, 1, message, sizeof(message));
        if (status == 0) {
            WriteDrawLine(("postdraw-live-depth-reference=failed=" +
                           std::string(message) + "\n")
                              .c_str());
            post->Release();
            return;
        }
        WriteDrawLine("postdraw-live-depth-reference=applied\n");
        post->depth_reference = false;
        if (post->before_handle != nullptr) {
            CloseHandle(post->before_handle);
            post->before_handle = nullptr;
        }
        if (post->reference_handle != nullptr) {
            CloseHandle(post->reference_handle);
            post->reference_handle = nullptr;
        }
        if (post->before_texture != nullptr) {
            post->before_texture->Release();
            post->before_texture = nullptr;
        }
        if (post->reference_texture != nullptr) {
            post->reference_texture->Release();
            post->reference_texture = nullptr;
        }
    }
    IDXGIKeyedMutex* color_mutex = nullptr;
    IDXGIKeyedMutex* flag_mutex = nullptr;
    bool acquired = false;
    bool acquired_flag = false;
    if (SUCCEEDED(post->color->QueryInterface(IID_PPV_ARGS(&color_mutex))) &&
        color_mutex != nullptr) {
        const HRESULT hr = color_mutex->AcquireSync(1, 5000);
        acquired = hr == S_OK || hr == WAIT_ABANDONED;
    }
    if (SUCCEEDED(post->flag->QueryInterface(IID_PPV_ARGS(&flag_mutex))) &&
        flag_mutex != nullptr) {
        const HRESULT hr = flag_mutex->AcquireSync(1, 5000);
        acquired_flag = hr == S_OK || hr == WAIT_ABANDONED;
    }
    if (!acquired || !acquired_flag) {
        WriteDrawLine("postdraw-sync-failed\n");
        if (acquired) color_mutex->ReleaseSync(0);
        if (acquired_flag) flag_mutex->ReleaseSync(0);
        if (color_mutex != nullptr) color_mutex->Release();
        if (flag_mutex != nullptr) flag_mutex->Release();
        post->Release();
        return;
    }
    ID3D11VertexShader* old_vs = nullptr;
    ID3D11PixelShader* old_ps = nullptr;
    ID3D11GeometryShader* old_gs = nullptr;
    ID3D11HullShader* old_hs = nullptr;
    ID3D11DomainShader* old_ds = nullptr;
    ID3D11ClassInstance* vs_instances[256] = {};
    ID3D11ClassInstance* ps_instances[256] = {};
    ID3D11ClassInstance* gs_instances[256] = {};
    ID3D11ClassInstance* hs_instances[256] = {};
    ID3D11ClassInstance* ds_instances[256] = {};
    UINT vs_count = 256;
    UINT ps_count = 256;
    UINT gs_count = 256;
    UINT hs_count = 256;
    UINT ds_count = 256;
    ID3D11Predicate* old_predication = nullptr;
    BOOL old_predication_value = FALSE;
    ID3D11InputLayout* old_layout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY old_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11BlendState* old_blend = nullptr;
    FLOAT old_blend_factor[4] = {};
    UINT old_sample_mask = 0;
    ID3D11DepthStencilState* old_depth = nullptr;
    UINT old_stencil_ref = 0;
    ID3D11RasterizerState* old_raster = nullptr;
    ID3D11ShaderResourceView* old_srv0 = nullptr;
    ID3D11ShaderResourceView* old_srv1 = nullptr;
    ID3D11SamplerState* old_sampler = nullptr;
    context->VSGetShader(&old_vs, vs_instances, &vs_count);
    context->PSGetShader(&old_ps, ps_instances, &ps_count);
    context->GSGetShader(&old_gs, gs_instances, &gs_count);
    context->HSGetShader(&old_hs, hs_instances, &hs_count);
    context->DSGetShader(&old_ds, ds_instances, &ds_count);
    context->GetPredication(&old_predication, &old_predication_value);
    context->IAGetInputLayout(&old_layout);
    context->IAGetPrimitiveTopology(&old_topology);
    context->OMGetBlendState(&old_blend, old_blend_factor, &old_sample_mask);
    context->OMGetDepthStencilState(&old_depth, &old_stencil_ref);
    context->RSGetState(&old_raster);
    context->PSGetShaderResources(0, 1, &old_srv0);
    context->PSGetShaderResources(1, 1, &old_srv1);
    context->PSGetSamplers(0, 1, &old_sampler);
    UINT viewport_count = 16;
    D3D11_VIEWPORT viewports[16] = {};
    context->RSGetViewports(&viewport_count, viewports);
    UINT scissor_count = 16;
    D3D11_RECT scissors[16] = {};
    context->RSGetScissorRects(&scissor_count, scissors);
    context->SetPredication(nullptr, FALSE);
    if (LiveRenderPostDrawPoisonEnabled()) {
        const float poison[4] = {1.0f / 255.0f, 2.0f / 255.0f,
                                 3.0f / 255.0f, 1.0f};
        context->ClearRenderTargetView(post->target_rtv, poison);
        WriteDrawLine("postdraw-poison=1\n");
    }

    D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(post->width),
                            static_cast<float>(post->height), 0.0f, 1.0f};
    ID3D11ShaderResourceView* srvs[2] = {post->color_srv, post->flag_srv};
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(post->vs, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(post->ps, nullptr, 0);
    context->PSSetShaderResources(0, 2, srvs);
    context->PSSetSamplers(0, 1, &post->sampler);
    context->OMSetBlendState(post->blend, nullptr, 0xFFFFFFFFu);
    context->OMSetDepthStencilState(post->depth, 0);
    context->RSSetState(post->raster);
    context->RSSetViewports(1, &viewport);
    ContextHookOriginals* originals = OriginalsForContext(context);
    if (originals != nullptr && originals->draw != nullptr) {
        originals->draw(context, 3, 0);
    } else {
        context->Draw(3, 0);
    }
    if (LiveRenderPostDrawCaptureRequested()) {
        uint32_t flag_value = 0;
        if (ReadPostDrawFlag(context, post, &flag_value)) {
            char flag_line[48] = {};
            std::snprintf(flag_line, sizeof(flag_line), "postdraw-flag=%u\n",
                          flag_value);
            WriteDrawLine(flag_line);
        } else {
            WriteDrawLine("postdraw-flag-unavailable\n");
        }
    }
    CapturePostDrawTarget(context, post);

    context->VSSetShader(old_vs, vs_instances, vs_count);
    context->GSSetShader(old_gs, gs_instances, gs_count);
    context->HSSetShader(old_hs, hs_instances, hs_count);
    context->DSSetShader(old_ds, ds_instances, ds_count);
    context->PSSetShader(old_ps, ps_instances, ps_count);
    context->SetPredication(old_predication, old_predication_value);
    context->IASetInputLayout(old_layout);
    context->IASetPrimitiveTopology(old_topology);
    context->OMSetBlendState(old_blend, old_blend_factor, old_sample_mask);
    context->OMSetDepthStencilState(old_depth, old_stencil_ref);
    context->RSSetState(old_raster);
    context->PSSetShaderResources(0, 1, &old_srv0);
    context->PSSetShaderResources(1, 1, &old_srv1);
    context->PSSetSamplers(0, 1, &old_sampler);
    context->RSSetViewports(viewport_count, viewports);
    context->RSSetScissorRects(scissor_count, scissors);
    for (UINT i = 0; i < vs_count; ++i) {
        if (vs_instances[i] != nullptr) vs_instances[i]->Release();
    }
    for (UINT i = 0; i < ps_count; ++i) {
        if (ps_instances[i] != nullptr) ps_instances[i]->Release();
    }
    for (UINT i = 0; i < gs_count; ++i) {
        if (gs_instances[i] != nullptr) gs_instances[i]->Release();
    }
    for (UINT i = 0; i < hs_count; ++i) {
        if (hs_instances[i] != nullptr) hs_instances[i]->Release();
    }
    for (UINT i = 0; i < ds_count; ++i) {
        if (ds_instances[i] != nullptr) ds_instances[i]->Release();
    }
    if (old_predication != nullptr) old_predication->Release();
    if (old_vs != nullptr) old_vs->Release();
    if (old_ps != nullptr) old_ps->Release();
    if (old_gs != nullptr) old_gs->Release();
    if (old_hs != nullptr) old_hs->Release();
    if (old_ds != nullptr) old_ds->Release();
    if (old_layout != nullptr) old_layout->Release();
    if (old_blend != nullptr) old_blend->Release();
    if (old_depth != nullptr) old_depth->Release();
    if (old_raster != nullptr) old_raster->Release();
    if (old_srv0 != nullptr) old_srv0->Release();
    if (old_srv1 != nullptr) old_srv1->Release();
    if (old_sampler != nullptr) old_sampler->Release();
    if (post->depth_bundle != nullptr) {
        uint32_t reference_flag = 0;
        if (ReadPostDrawFlag(context, post, &reference_flag)) {
            char reference_line[64] = {};
            std::snprintf(reference_line, sizeof(reference_line),
                          "postdraw-live-depth-reference=flag=%u\n",
                          reference_flag);
            WriteDrawLine(reference_line);
        } else {
            WriteDrawLine("postdraw-live-depth-reference=flag-unavailable\n");
        }
    }
    color_mutex->ReleaseSync(0);
    flag_mutex->ReleaseSync(0);
    color_mutex->Release();
    flag_mutex->Release();
    WriteDrawLine("postdraw-applied\n");
    post->Release();
}

inline bool ReplaceCurrentRenderTarget(ID3D11DeviceContext* context) {
    ReplacementCapture& state = ReplacementState();
    if (!EnsureReplacementLoaded(&state)) return false;
    ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* depth = nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, &depth);
    if (depth != nullptr) depth->Release();
    ID3D11RenderTargetView* rtv = nullptr;
    UINT non_null = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (views[i] == nullptr) continue;
        if (non_null == 0) {
            rtv = views[i];
        } else {
            views[i]->Release();
        }
        ++non_null;
    }
    if (non_null != 1 || rtv == nullptr) {
        if (rtv != nullptr) rtv->Release();
        WriteDrawLine("replace-mrt-unsupported\n");
        return false;
    }
    D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
    rtv->GetDesc(&rtv_desc);
    ID3D11Resource* resource = nullptr;
    rtv->GetResource(&resource);
    ID3D11Texture2D* texture = nullptr;
    if (resource != nullptr) resource->QueryInterface(IID_PPV_ARGS(&texture));
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    bool ok = texture != nullptr && device != nullptr &&
              static_cast<uint32_t>(rtv_desc.Format) == state.format &&
              rtv_desc.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D &&
              rtv_desc.Texture2D.MipSlice == 0;
    D3D11_TEXTURE2D_DESC desc{};
    if (ok) {
        texture->GetDesc(&desc);
        ok = desc.Width == state.width && desc.Height == state.height &&
             desc.SampleDesc.Count == 1 && desc.Usage == D3D11_USAGE_DEFAULT &&
             desc.MipLevels == 1 && desc.ArraySize == 1 &&
             (desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ||
              desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
              desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    }
    const bool control = ReplacementControlEnabled();
    bool shared_uploaded = false;
    if (ok && LiveRenderEnabled() && !control && LiveRenderSharedEnabled()) {
        std::string shared_error;
        const SharedLiveResult shared_result =
            RenderLiveDrawShared(&state, device, texture, context, &shared_error);
        if (shared_result == SharedLiveResult::Uploaded) {
            WriteDrawLine("replace-shared-upload\n");
            shared_uploaded = true;
        } else if (shared_result == SharedLiveResult::Unverified) {
            // The copy was issued but could not be confirmed. Skip the draw to
            // avoid running a fallback over a possibly modified target; this is
            // an explicit safe-skip, not a successful upload marker.
            WriteDrawLine("replace-shared-unverified\n");
            shared_uploaded = true;
        } else {
            WriteDrawLine("live-render-shared-fallback\n");
        }
    }
    std::vector<uint8_t> live_pixels;
    const std::vector<uint8_t>* source = &state.pixels;
    if (ok && !shared_uploaded && LiveRenderEnabled() && !control) {
        std::string live_error;
        if (RenderLiveDraw(&state, &live_pixels, &live_error)) {
            source = &live_pixels;
        } else {
            WriteDrawLine("live-render-status=fallback\n");
            WriteDrawLine("live-render-fallback\n");
            if (device != nullptr) device->Release();
            if (texture != nullptr) texture->Release();
            if (resource != nullptr) resource->Release();
            rtv->Release();
            return false;
        }
    }
    ID3D11Texture2D* staging = nullptr;
    if (ok && !shared_uploaded) {
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        staging_desc.MiscFlags = 0;
        ok = SUCCEEDED(device->CreateTexture2D(&staging_desc, nullptr, &staging)) &&
             staging != nullptr;
    }
    if (ok && !shared_uploaded) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ok = SUCCEEDED(context->Map(staging, 0, D3D11_MAP_WRITE, 0, &mapped));
        if (ok) {
            for (uint32_t y = 0; y < state.height; ++y) {
                auto* row = static_cast<uint8_t*>(mapped.pData) +
                            static_cast<size_t>(y) * mapped.RowPitch;
                if (control) {
                    for (uint32_t x = 0; x < state.width; ++x) {
                        row[x * 4 + 0] = 255;
                        row[x * 4 + 1] = 0;
                        row[x * 4 + 2] = 255;
                        row[x * 4 + 3] = 255;
                    }
                } else {
                    std::memcpy(row,
                                source->data() + static_cast<size_t>(y) * state.width * 4,
                                static_cast<size_t>(state.width) * 4);
                }
            }
            context->Unmap(staging, 0);
            context->CopyResource(texture, staging);
            ok = device->GetDeviceRemovedReason() == S_OK;
            if (ok) {
                WriteDrawLine(control ? "replace-control\n" : "replace-upload\n");
            } else {
                WriteDrawLine("replace-copy-failed\n");
            }
        }
    }
    if (staging != nullptr) staging->Release();
    if (device != nullptr) device->Release();
    if (texture != nullptr) texture->Release();
    if (resource != nullptr) resource->Release();
    rtv->Release();
    return ok;
}

inline void InstallDrawHooks(ID3D11DeviceContext* context) {
    if (context == nullptr) return;
    if (DrawLogPath().empty() && !FullDrawCaptureConfigured() &&
        !ReplacementConfigured()) {
        return;
    }
    void** vtable = *reinterpret_cast<void***>(context);
    if (vtable == nullptr) return;
    const bool deferred = context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED;
    bool created = false;
    ContextHookOriginals* originals = EnsureHookTable(vtable, &created);
    if (originals == nullptr) return;
    bool complete = false;
    {
        std::lock_guard<std::mutex> lock(HookTableMutex());
        PatchAllHookSlots(vtable, originals);
        complete = HookSlotsComplete(vtable);
    }
    if (created) {
        WriteDrawLine(deferred ? "install deferred\n" : "install immediate\n");
    }
    if (!complete) {
        WriteDrawLine("install-incomplete\n");
    }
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
        const HRESULT hr = real_->CreateInputLayout(desc, count, bytecode, bytecode_size, layout);
        if (SUCCEEDED(hr) && layout != nullptr && *layout != nullptr) {
            RememberInputLayout(*layout, desc, count);
        }
        return hr;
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
