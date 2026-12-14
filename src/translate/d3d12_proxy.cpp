// Vultra D3D12 pass-through proxy (first increment).
//
// Exports the d3d12.dll surface: the .def forwards every export to
// `d3d12_real.dll` (a copy of the system DLL staged beside the application)
// except D3D12CreateDevice, which is implemented here to log the requested
// adapter and feature level before forwarding. This is the interception
// foundation for a D3D12 translation path; it does not translate anything yet.

#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcommon.h>
#include <dxgi.h>

#include <atomic>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>
#include <cwchar>
#include <string>

namespace {

struct RealD3d12State {
    HMODULE module = nullptr;
    std::wstring path;
};

RealD3d12State g_state;
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK InitRealD3d12(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;
    std::wstring requested(directory, length);
    requested += L"\\d3d12.dll";
    HMODULE loaded = LoadLibraryW(requested.c_str());
    if (loaded == nullptr) return TRUE;

    // Guard against the loader returning this proxy under its substituted name.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitRealD3d12), &self);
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
    g_state.path.assign(loaded_path, loaded_length);
    return TRUE;
}

HMODULE LoadRealD3d12() {
    InitOnceExecuteOnce(&g_init_once, InitRealD3d12, nullptr, nullptr);
    return g_state.module;
}

template <typename T>
T RealProc(const char* name) {
    HMODULE module = LoadRealD3d12();
    if (module == nullptr) return nullptr;
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

void LogLine(const std::string& line) {
    wchar_t path[MAX_PATH] = {};
    DWORD length = GetEnvironmentVariableW(L"VULTRA_D3D12_LOG", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        length = GetTempPathW(MAX_PATH, path);
        if (length == 0 || length + 18 >= MAX_PATH) return;
        wcscat_s(path, L"vultra-d3d12.log");
    }
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written,
              nullptr);
    CloseHandle(file);
}

HRESULT ProcNotFound() {
    return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}

} // namespace

namespace {

// Generic COM forwarder: the wrapper's vtable entries are x64 thunks that put
// the real object in rcx and jump to its method, preserving every other
// argument register. Selected slots are overridden with real implementations.
bool g_helper_loaded = false;

HMODULE HelperModule() {
    static HMODULE module = [] {
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&HelperModule), &self);
        wchar_t path[MAX_PATH] = {};
        if (self == nullptr || GetModuleFileNameW(self, path, MAX_PATH) == 0) {
            return static_cast<HMODULE>(nullptr);
        }
        std::wstring helper(path);
        const size_t slash = helper.find_last_of(L"\\");
        if (slash == std::wstring::npos) return static_cast<HMODULE>(nullptr);
        helper = helper.substr(0, slash + 1) + L"vultra_d3d12_render.dll";
        HMODULE loaded = LoadLibraryW(helper.c_str());
        if (loaded != nullptr) g_helper_loaded = true;
        return loaded;
    }();
    return module;
}

template <typename T>
T HelperProc(const char* name) {
    HMODULE module = HelperModule();
    if (module == nullptr) return nullptr;
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

// Command queue interception: the runtime must always receive the real
// command-list pointers, so wrappers are translated back before executing.
constexpr uint32_t kQueueSlots = 32;
constexpr uint32_t kExecuteCommandListsSlot = 10;
std::map<ID3D12CommandList*, ID3D12CommandList*> g_list_reals;
// Shadow stream of the commands recorded on the wrapped list.
std::vector<std::string> g_shadow_stream;
ID3D12Resource* g_last_rtv_resource = nullptr;
// GPU virtual address -> resource/size, so a vertex-buffer view can be
// resolved back to its resource.
struct VaResource {
    UINT64 address = 0;
    UINT64 size = 0;
    ID3D12Resource* resource = nullptr;
};
std::vector<VaResource> g_va_resources;
// Descriptor heap and the CBV descriptors written into it.
ID3D12DescriptorHeap* g_descriptor_heap = nullptr;
std::map<SIZE_T, ID3D12Resource*> g_cbv_descriptors;
std::map<SIZE_T, ID3D12Resource*> g_srv_descriptors;
std::map<SIZE_T, ID3D12Resource*> g_uav_descriptors;
ID3D12Resource* g_last_uav_resource = nullptr;
// The real queue and device, used for internal readbacks.
ID3D12CommandQueue* g_real_queue = nullptr;
ID3D12Device* g_real_device = nullptr;

// Render-target view handle -> resource, and resource -> Vulkan mirror id.
std::map<SIZE_T, ID3D12Resource*> g_rtv_resources;
std::map<ID3D12Resource*, unsigned long long> g_resource_mirrors;

struct ForwardedObject {
    void** vtable = nullptr;
    IUnknown* real = nullptr;
    void* thunk_memory = nullptr;
    IID primary_iid{};
    std::atomic<ULONG> references{1};
};

HRESULT STDMETHODCALLTYPE ForwardedQueryInterface(IUnknown* self, REFIID riid,
                                                  void** out) {
    if (out == nullptr) return E_POINTER;
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    if (riid == __uuidof(IUnknown) || IsEqualIID(riid, object->primary_iid)) {
        *out = self;
        ++object->references;
        return S_OK;
    }
    return reinterpret_cast<ForwardedObject*>(self)->real->QueryInterface(riid,
                                                                          out);
}

ULONG STDMETHODCALLTYPE ForwardedAddRef(IUnknown* self) {
    return ++reinterpret_cast<ForwardedObject*>(self)->references;
}

ULONG STDMETHODCALLTYPE ForwardedRelease(IUnknown* self) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    const ULONG remaining = --object->references;
    if (remaining == 0) {
        if (g_helper_loaded &&
            IsEqualIID(object->primary_iid, __uuidof(ID3D12Device))) {
            // Last release of the device wrapper: destroy the Vulkan side from
            // the application thread, before any DLL unload.
            using ShutdownFn = void (*)();
            if (const auto shutdown = HelperProc<ShutdownFn>(
                    "vultra_d3d12_shutdown")) {
                shutdown();
            }
        }
        object->real->Release();
        VirtualFree(object->thunk_memory, 0, MEM_RELEASE);
        delete[] object->vtable;
        delete object;
    }
    return remaining;
}

// Builds a vtable of forwarding thunks for `slots` methods of `real`.
bool BuildForwardingVTable(IUnknown* real, uint32_t slots, void*** vtable_out,
                           void** thunk_memory_out) {
    constexpr size_t kThunkSize = 24;
    auto* code = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, kThunkSize * slots, MEM_COMMIT | MEM_RESERVE,
                     PAGE_EXECUTE_READWRITE));
    if (code == nullptr) return false;
    auto** vtable = new void*[slots];
    void** real_vtable = *reinterpret_cast<void***>(real);
    for (uint32_t index = 0; index < slots; ++index) {
        uint8_t* thunk = code + index * kThunkSize;
        size_t offset = 0;
        thunk[offset++] = 0x48;  // mov rcx, imm64
        thunk[offset++] = 0xB9;
        std::memcpy(thunk + offset, &real, 8);
        offset += 8;
        thunk[offset++] = 0x48;  // mov rax, imm64
        thunk[offset++] = 0xB8;
        void* target = real_vtable[index];
        std::memcpy(thunk + offset, &target, 8);
        offset += 8;
        thunk[offset++] = 0xFF;  // jmp rax
        thunk[offset++] = 0xE0;
        vtable[index] = thunk;
    }
    *vtable_out = vtable;
    *thunk_memory_out = code;
    return true;
}

// The real objects implement the newest interfaces (ID3D12Device10,
// ID3D12GraphicsCommandList7...), whose methods are appended to the same
// vtable, so the wrapper covers the whole surface.
constexpr uint32_t kDeviceSlots = 64;
constexpr uint32_t kCommandListSlots = 128;
// IUnknown 3 + ID3D12Object 4 + ID3D12DeviceChild 1 + CreateCommandList is 12
// in ID3D12Device's own list.
constexpr uint32_t kCreateCommandListSlot = 12;
// ID3D12Device::CreateCommittedResource (IUnknown 3 + ID3D12Object 4 + 20).
constexpr uint32_t kCreateCommittedResourceSlot = 27;

ID3D12GraphicsCommandList* WrapCommandList(ID3D12GraphicsCommandList* real);

void* WrapObject(IUnknown* real, uint32_t slots, REFIID primary_iid);

HRESULT STDMETHODCALLTYPE OverrideCreateDescriptorHeap(
    ID3D12Device* self, const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID riid,
    void** heap) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    auto* real = static_cast<ID3D12Device*>(object->real);
    const HRESULT hr = real->CreateDescriptorHeap(desc, riid, heap);
    if (SUCCEEDED(hr) && heap != nullptr && *heap != nullptr && desc != nullptr &&
        desc->Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        g_descriptor_heap = static_cast<ID3D12DescriptorHeap*>(*heap);
    }
    return hr;
}

void STDMETHODCALLTYPE OverrideCreateConstantBufferView(
    ID3D12Device* self, const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc,
    D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12Device*>(object->real)->CreateConstantBufferView(desc,
                                                                      handle);
    if (desc == nullptr) return;
    for (const auto& entry : g_va_resources) {
        if (desc->BufferLocation >= entry.address &&
            desc->BufferLocation < entry.address + entry.size) {
            g_cbv_descriptors[handle.ptr] = entry.resource;
            break;
        }
    }
}

void STDMETHODCALLTYPE OverrideCreateUnorderedAccessView(
    ID3D12Device* self, ID3D12Resource* resource,
    ID3D12Resource* counter_resource,
    const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc,
    D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12Device*>(object->real)->CreateUnorderedAccessView(
        resource, counter_resource, desc, handle);
    if (resource != nullptr) g_uav_descriptors[handle.ptr] = resource;
}

void STDMETHODCALLTYPE OverrideCreateShaderResourceView(
    ID3D12Device* self, ID3D12Resource* resource,
    const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
    D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12Device*>(object->real)->CreateShaderResourceView(
        resource, desc, handle);
    if (resource != nullptr) g_srv_descriptors[handle.ptr] = resource;
}

// Reads a texture back through the real queue and logs its first pixels.
// UAV textures are transitioned out of UNORDERED_ACCESS around the copy.
void ReadBackTexture(ID3D12Resource* resource, bool uav = false) {
    if (resource == nullptr || g_real_device == nullptr || g_real_queue == nullptr) {
        return;
    }
    const D3D12_RESOURCE_DESC desc = resource->GetDesc();
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return;
    const UINT width = static_cast<UINT>(desc.Width);
    const UINT height = desc.Height;
    const UINT64 bytes = static_cast<UINT64>(width) * height * 4;
    D3D12_HEAP_PROPERTIES read_heap{};
    read_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC read_desc{};
    read_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    read_desc.Width = bytes;
    read_desc.Height = 1;
    read_desc.DepthOrArraySize = 1;
    read_desc.MipLevels = 1;
    read_desc.SampleDesc.Count = 1;
    read_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* readback = nullptr;
    if (FAILED(g_real_device->CreateCommittedResource(
            &read_heap, D3D12_HEAP_FLAG_NONE, &read_desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)))) {
        return;
    }
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    g_real_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                         IID_PPV_ARGS(&allocator));
    g_real_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator,
                                     nullptr, IID_PPV_ARGS(&list));
    if (uav) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resource;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &barrier);
    }
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = resource;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = readback;
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint.Footprint.Format = desc.Format;
    destination.PlacedFootprint.Footprint.Width = width;
    destination.PlacedFootprint.Footprint.Height = height;
    destination.PlacedFootprint.Footprint.Depth = 1;
    destination.PlacedFootprint.Footprint.RowPitch = width * 4;
    list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    if (uav) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resource;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &barrier);
    }
    list->Close();
    ID3D12CommandList* lists[] = {list};
    g_real_queue->ExecuteCommandLists(1, lists);
    ID3D12Fence* fence = nullptr;
    g_real_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (fence != nullptr && event != nullptr) {
        g_real_queue->Signal(fence, 5);
        fence->SetEventOnCompletion(5, event);
        WaitForSingleObject(event, 5000);
        CloseHandle(event);
    }
    void* mapped = nullptr;
    if (SUCCEEDED(readback->Map(0, nullptr, &mapped)) && mapped != nullptr) {
        const auto* pixels = static_cast<const unsigned char*>(mapped);
        char line[256] = {};
        std::snprintf(line, sizeof(line),
                      "%s texture readback %ux%u first=%u,%u,%u,%u second=%u,%u,%u,%u",
                      uav ? "UAV" : "SRV", width, height, pixels[0], pixels[1],
                      pixels[2], pixels[3], pixels[4], pixels[5], pixels[6],
                      pixels[7]);
        LogLine(line);
        if (uav) {
            unsigned long long checksum = 0xcbf29ce484222325ull;
            for (UINT64 i = 0; i < bytes; ++i) {
                checksum ^= pixels[i];
                checksum *= 0x100000001b3ull;
            }
            char sum_line[128] = {};
            std::snprintf(sum_line, sizeof(sum_line),
                          "UAV d3d12 checksum=0x%016llX", checksum);
            LogLine(sum_line);
        }
        using SetTextureFn = int (*)(const void*, size_t, unsigned, unsigned,
                                     char*, size_t);
        const auto set_texture =
            HelperProc<SetTextureFn>("vultra_d3d12_set_texture");
        if (set_texture != nullptr) {
            char texture_error[256] = {};
            const int status = set_texture(pixels, static_cast<size_t>(width) *
                                                        height * 4,
                                           width, height, texture_error,
                                           sizeof(texture_error));
            LogLine(std::string("texture handoff status=") +
                    std::to_string(status) + " " + texture_error);
        }
        readback->Unmap(0, nullptr);
    }
    if (fence != nullptr) fence->Release();
    if (list != nullptr) list->Release();
    if (allocator != nullptr) allocator->Release();
    readback->Release();
}

void STDMETHODCALLTYPE OverrideSetGraphicsRootDescriptorTable(
    ID3D12GraphicsCommandList* self, UINT root_parameter_index,
    D3D12_GPU_DESCRIPTOR_HANDLE base_descriptor) {
    LogLine("SetGraphicsRootDescriptorTable override index=" +
            std::to_string(root_parameter_index) + " gpu=" +
            std::to_string(base_descriptor.ptr));
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12GraphicsCommandList*>(object->real)
        ->SetGraphicsRootDescriptorTable(root_parameter_index, base_descriptor);
    g_shadow_stream.push_back("SetGraphicsRootDescriptorTable index=" +
                              std::to_string(root_parameter_index));
    if (g_descriptor_heap == nullptr || base_descriptor.ptr == 0) return;
    const SIZE_T gpu_base2 =
        g_descriptor_heap->GetGPUDescriptorHandleForHeapStart().ptr;
    const SIZE_T cpu_base2 =
        g_descriptor_heap->GetCPUDescriptorHandleForHeapStart().ptr;
    if (root_parameter_index == 1) {
        const auto srv =
            g_srv_descriptors.find(cpu_base2 + (base_descriptor.ptr - gpu_base2));
        if (srv != g_srv_descriptors.end()) ReadBackTexture(srv->second);
        return;
    }
    if (root_parameter_index == 2) {
        // The UAV is written by the draw, so it is read back after execution.
        const auto uav =
            g_uav_descriptors.find(cpu_base2 + (base_descriptor.ptr - gpu_base2));
        if (uav != g_uav_descriptors.end()) {
            g_last_uav_resource = uav->second;
            const D3D12_RESOURCE_DESC uav_resource_desc = uav->second->GetDesc();
            using SetUavFn = void (*)(unsigned, unsigned);
            const auto set_uav = HelperProc<SetUavFn>("vultra_d3d12_set_uav");
            if (set_uav != nullptr) {
                set_uav(static_cast<unsigned>(uav_resource_desc.Width),
                        uav_resource_desc.Height);
                LogLine("UAV bound to the helper");
            }
        }
        return;
    }
    if (root_parameter_index != 0) return;
    const SIZE_T gpu_base =
        g_descriptor_heap->GetGPUDescriptorHandleForHeapStart().ptr;
    const SIZE_T cpu_base =
        g_descriptor_heap->GetCPUDescriptorHandleForHeapStart().ptr;
    const auto found = g_cbv_descriptors.find(cpu_base + (base_descriptor.ptr - gpu_base));
    if (found == g_cbv_descriptors.end()) return;
    ID3D12Resource* resource = found->second;
    void* mapped = nullptr;
    if (FAILED(resource->Map(0, nullptr, &mapped)) || mapped == nullptr) return;
    using SetCbFn = int (*)(const void*, size_t, char*, size_t);
    const auto set_cb = HelperProc<SetCbFn>("vultra_d3d12_set_constant_buffer");
    if (set_cb != nullptr) {
        char cb_error[256] = {};
        const int status = set_cb(mapped, 256, cb_error, sizeof(cb_error));
        LogLine(std::string("descriptor table CB status=") + std::to_string(status) +
                " " + cb_error);
    }
    resource->Unmap(0, nullptr);
}

void STDMETHODCALLTYPE OverrideSetGraphicsRootConstantBufferView(
    ID3D12GraphicsCommandList* self, UINT root_parameter_index,
    D3D12_GPU_VIRTUAL_ADDRESS address) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12GraphicsCommandList*>(object->real)
        ->SetGraphicsRootConstantBufferView(root_parameter_index, address);
    g_shadow_stream.push_back("SetGraphicsRootConstantBufferView index=" +
                              std::to_string(root_parameter_index));
    ID3D12Resource* resource = nullptr;
    UINT64 base = 0;
    for (const auto& entry : g_va_resources) {
        if (address >= entry.address && address < entry.address + entry.size) {
            resource = entry.resource;
            base = entry.address;
            break;
        }
    }
    if (resource == nullptr) return;
    void* mapped = nullptr;
    if (FAILED(resource->Map(0, nullptr, &mapped)) || mapped == nullptr) return;
    const auto* bytes = static_cast<const unsigned char*>(mapped) + (address - base);
    using SetCbFn = int (*)(const void*, size_t, char*, size_t);
    const auto set_cb = HelperProc<SetCbFn>("vultra_d3d12_set_constant_buffer");
    if (set_cb != nullptr) {
        char cb_error[256] = {};
        const int status = set_cb(bytes, 256, cb_error, sizeof(cb_error));
        LogLine(std::string("constant buffer status=") + std::to_string(status) +
                " " + cb_error);
    }
    resource->Unmap(0, nullptr);
}

void STDMETHODCALLTYPE OverrideIASetVertexBuffers(
    ID3D12GraphicsCommandList* self, UINT start_slot, UINT count,
    const D3D12_VERTEX_BUFFER_VIEW* views) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12GraphicsCommandList*>(object->real)->IASetVertexBuffers(
        start_slot, count, views);
    g_shadow_stream.push_back("IASetVertexBuffers slots=" +
                              std::to_string(count));
    if (start_slot != 0 || count == 0 || views == nullptr ||
        views[0].BufferLocation == 0 || views[0].SizeInBytes == 0 ||
        views[0].SizeInBytes > 16 * 1024 * 1024) {
        return;
    }
    ID3D12Resource* resource = nullptr;
    UINT64 base = 0;
    for (const auto& entry : g_va_resources) {
        if (views[0].BufferLocation >= entry.address &&
            views[0].BufferLocation < entry.address + entry.size) {
            resource = entry.resource;
            base = entry.address;
            break;
        }
    }
    if (resource == nullptr) return;
    void* mapped = nullptr;
    if (FAILED(resource->Map(0, nullptr, &mapped)) || mapped == nullptr) return;
    const auto* bytes = static_cast<const unsigned char*>(mapped) +
                        (views[0].BufferLocation - base);
    using SetVertexFn = int (*)(const void*, size_t, unsigned, char*, size_t);
    const auto set_vertex = HelperProc<SetVertexFn>("vultra_d3d12_set_vertex_data");
    if (set_vertex != nullptr) {
        char vertex_error[256] = {};
        const int status = set_vertex(bytes, views[0].SizeInBytes,
                                      views[0].StrideInBytes, vertex_error,
                                      sizeof(vertex_error));
        LogLine(std::string("vertex data status=") + std::to_string(status) +
                " bytes=" + std::to_string(views[0].SizeInBytes) + " stride=" +
                std::to_string(views[0].StrideInBytes) + " " + vertex_error);
    }
    resource->Unmap(0, nullptr);
}

void STDMETHODCALLTYPE OverrideOMSetRenderTargets(
    ID3D12GraphicsCommandList* self, UINT count,
    const D3D12_CPU_DESCRIPTOR_HANDLE* handles, BOOL single_handle,
    const D3D12_CPU_DESCRIPTOR_HANDLE* depth_stencil) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12GraphicsCommandList*>(object->real)->OMSetRenderTargets(
        count, handles, single_handle, depth_stencil);
    g_shadow_stream.push_back("OMSetRenderTargets targets=" +
                              std::to_string(count));
    if (count > 0 && handles != nullptr && handles[0].ptr != 0) {
        const auto resource = g_rtv_resources.find(handles[0].ptr);
        g_last_rtv_resource =
            resource != g_rtv_resources.end() ? resource->second : nullptr;
    }
}

void STDMETHODCALLTYPE OverrideSetPipelineState(
    ID3D12GraphicsCommandList* self, ID3D12PipelineState* pipeline_state) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12GraphicsCommandList*>(object->real)->SetPipelineState(
        pipeline_state);
    g_shadow_stream.push_back("SetPipelineState");
}

void STDMETHODCALLTYPE OverrideDrawInstanced(
    ID3D12GraphicsCommandList* self, UINT vertex_count, UINT instance_count,
    UINT start_vertex, UINT start_instance) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    static_cast<ID3D12GraphicsCommandList*>(object->real)->DrawInstanced(
        vertex_count, instance_count, start_vertex, start_instance);
    g_shadow_stream.push_back("DrawInstanced vertices=" +
                              std::to_string(vertex_count));
}

void STDMETHODCALLTYPE OverrideExecuteCommandLists(
    ID3D12CommandQueue* self, UINT count, ID3D12CommandList* const* lists) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    auto* real = static_cast<ID3D12CommandQueue*>(object->real);
    LogLine("ID3D12CommandQueue::ExecuteCommandLists count=" +
            std::to_string(count));
    for (const auto& command : g_shadow_stream) {
        LogLine("shadow: " + command);
    }
    const bool has_draw =
        std::any_of(g_shadow_stream.begin(), g_shadow_stream.end(),
                    [](const std::string& command) {
                        return command.rfind("Draw", 0) == 0;
                    });
    // Translate the recorded stream into the Vulkan render at execute time.
    if (has_draw && g_last_rtv_resource != nullptr) {
        const auto mirror = g_resource_mirrors.find(g_last_rtv_resource);
        if (mirror != g_resource_mirrors.end()) {
            using DrawTestFn = unsigned long long (*)(unsigned long long, char*,
                                                      size_t);
            const auto draw_test =
                HelperProc<DrawTestFn>("vultra_d3d12_draw_test");
            if (draw_test != nullptr) {
                char draw_error[256] = {};
                const unsigned long long checksum = draw_test(
                    mirror->second, draw_error, sizeof(draw_error));
                char line[320] = {};
                std::snprintf(line, sizeof(line),
                              "translated draw checksum=0x%016llX %s", checksum,
                              draw_error);
                LogLine(line);
            }
        }
    }
    g_shadow_stream.clear();
    std::vector<ID3D12CommandList*> translated(count);
    for (UINT i = 0; i < count; ++i) {
        const auto found = g_list_reals.find(lists[i]);
        translated[i] = found != g_list_reals.end() ? found->second : lists[i];
    }
    real->ExecuteCommandLists(count, translated.data());
    if (g_last_uav_resource != nullptr) {
        ReadBackTexture(g_last_uav_resource, true);
    }
}

HRESULT STDMETHODCALLTYPE OverrideCreateCommandQueue(
    ID3D12Device* self, const D3D12_COMMAND_QUEUE_DESC* desc, REFIID riid,
    void** queue) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    auto* real = static_cast<ID3D12Device*>(object->real);
    const HRESULT hr = real->CreateCommandQueue(desc, riid, queue);
    if (SUCCEEDED(hr) && queue != nullptr && *queue != nullptr) {
        g_real_queue = static_cast<ID3D12CommandQueue*>(*queue);
        g_real_device = real;
    }
    if (SUCCEEDED(hr) && queue != nullptr && *queue != nullptr &&
        riid == __uuidof(ID3D12CommandQueue)) {
        auto* wrapped = static_cast<ForwardedObject*>(WrapObject(
            static_cast<ID3D12CommandQueue*>(*queue), kQueueSlots,
            __uuidof(ID3D12CommandQueue)));
        if (wrapped != nullptr) {
            wrapped->vtable[kExecuteCommandListsSlot] =
                reinterpret_cast<void*>(&OverrideExecuteCommandLists);
            *queue = static_cast<ID3D12CommandQueue*>(
                reinterpret_cast<void*>(wrapped));
            LogLine("ID3D12CommandQueue wrapped");
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE OverrideCreateGraphicsPipelineState(
    ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc,
    REFIID riid, void** pipeline_state) {
    LogLine("ID3D12Device::CreateGraphicsPipelineState override entered");
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    auto* real = static_cast<ID3D12Device*>(object->real);
    const HRESULT hr =
        real->CreateGraphicsPipelineState(desc, riid, pipeline_state);
    if (SUCCEEDED(hr) && desc != nullptr && desc->VS.pShaderBytecode != nullptr &&
        desc->PS.pShaderBytecode != nullptr) {
        using SetPipelineFn = int (*)(const void*, size_t, const void*, size_t,
                                      char*, size_t);
        const auto set_pipeline =
            HelperProc<SetPipelineFn>("vultra_d3d12_set_pipeline");
        LogLine(std::string("pipeline capture: vs=") +
                std::to_string(desc->VS.BytecodeLength) + " ps=" +
                std::to_string(desc->PS.BytecodeLength) + " setter=" +
                (set_pipeline != nullptr ? "1" : "0"));
        if (set_pipeline != nullptr) {
            char pipeline_error[256] = {};
            const int status = set_pipeline(
                desc->VS.pShaderBytecode, desc->VS.BytecodeLength,
                desc->PS.pShaderBytecode, desc->PS.BytecodeLength,
                pipeline_error, sizeof(pipeline_error));
            LogLine(std::string("D3D12 pipeline translated status=") +
                    std::to_string(status) + " " + pipeline_error);
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE OverrideCreateRenderTargetView(
    ID3D12Device* self, ID3D12Resource* resource,
    const D3D12_RENDER_TARGET_VIEW_DESC* desc,
    D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    auto* real = static_cast<ID3D12Device*>(object->real);
    real->CreateRenderTargetView(resource, desc, handle);
    const HRESULT hr = S_OK;
    if (resource != nullptr) {
        g_rtv_resources[handle.ptr] = resource;
    }
    return hr;
}

void STDMETHODCALLTYPE OverrideClearRenderTargetView(
    ID3D12GraphicsCommandList* self, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
    const FLOAT color[4], UINT rect_count, const D3D12_RECT* rects) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    auto* real = static_cast<ID3D12GraphicsCommandList*>(object->real);
    real->ClearRenderTargetView(rtv, color, rect_count, rects);
    if (color != nullptr) {
        using SetClearFn = void (*)(float, float, float, float);
        const auto set_clear = HelperProc<SetClearFn>("vultra_d3d12_set_clear_color");
        if (set_clear != nullptr) {
            set_clear(color[0], color[1], color[2], color[3]);
        }
    }
    const auto resource = g_rtv_resources.find(rtv.ptr);
    if (resource != g_rtv_resources.end()) {
        const auto mirror = g_resource_mirrors.find(resource->second);
        if (mirror != g_resource_mirrors.end()) {
            using ClearFn = int (*)(unsigned long long, float, float, float, float);
            const auto clear = static_cast<ClearFn>(nullptr);  // bisect
            if (clear != nullptr) {
                const int status =
                    clear(mirror->second, color[0], color[1], color[2], color[3]);
                LogLine(std::string("Vulkan clear status=") +
                        std::to_string(status) + " id=" +
                        std::to_string(mirror->second));
            }
        }
    }
}

HRESULT STDMETHODCALLTYPE OverrideCreateCommandList(
    ID3D12Device* self, UINT node_mask, D3D12_COMMAND_LIST_TYPE type,
    ID3D12CommandAllocator* allocator, ID3D12PipelineState* initial_state,
    REFIID riid, void** command_list) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    auto* real = static_cast<ID3D12Device*>(object->real);
    const HRESULT hr = real->CreateCommandList(
        node_mask, type, allocator, initial_state, riid, command_list);
    char line[160] = {};
    std::snprintf(line, sizeof(line),
                  "ID3D12Device::CreateCommandList type=%u hr=0x%08X",
                  static_cast<unsigned>(type), static_cast<unsigned>(hr));
    LogLine(line);
    if (SUCCEEDED(hr) && command_list != nullptr && *command_list != nullptr &&
        riid == __uuidof(ID3D12GraphicsCommandList)) {
        auto* real_list = static_cast<ID3D12GraphicsCommandList*>(*command_list);
        ID3D12GraphicsCommandList* wrapped_list = WrapCommandList(real_list);
        if (wrapped_list != nullptr) {
            g_list_reals[reinterpret_cast<ID3D12CommandList*>(wrapped_list)] =
                reinterpret_cast<ID3D12CommandList*>(real_list);
            *command_list = wrapped_list;
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE OverrideCreateCommittedResource(
    ID3D12Device* self, const D3D12_HEAP_PROPERTIES* heap_properties,
    D3D12_HEAP_FLAGS heap_flags, const D3D12_RESOURCE_DESC* desc,
    D3D12_RESOURCE_STATES initial_state,
    const D3D12_CLEAR_VALUE* optimized_clear_value, REFIID riid,
    void** resource) {
    auto* object = reinterpret_cast<ForwardedObject*>(self);
    auto* real = static_cast<ID3D12Device*>(object->real);
    const HRESULT hr = real->CreateCommittedResource(
        heap_properties, heap_flags, desc, initial_state, optimized_clear_value,
        riid, resource);
    if (SUCCEEDED(hr) && desc != nullptr) {
        // The Vulkan side lives in a helper DLL: this proxy is d3d12.dll and
        // cannot link vultra_core.
        using MirrorFn = unsigned long long (*)(
            unsigned long long, unsigned, unsigned long long, unsigned, unsigned,
            unsigned, unsigned, char*, size_t);
        static const MirrorFn mirror =
            HelperProc<MirrorFn>("vultra_d3d12_mirror_resource");
        if (mirror != nullptr) {
            const LUID adapter_luid = real->GetAdapterLuid();
            unsigned long long luid_value = 0;
            std::memcpy(&luid_value, &adapter_luid, sizeof(luid_value));
            char mirror_error[256] = {};
            const unsigned long long mirror_id = mirror(
                luid_value, static_cast<unsigned>(desc->Dimension), desc->Width,
                desc->Height, desc->DepthOrArraySize,
                static_cast<unsigned>(desc->Format), desc->MipLevels,
                mirror_error, sizeof(mirror_error));
            const int status = mirror_id != 0 ? 0 : -1;
            if (mirror_id != 0 && resource != nullptr && *resource != nullptr) {
                auto* created = static_cast<ID3D12Resource*>(*resource);
                g_resource_mirrors[created] = mirror_id;
                g_va_resources.push_back({created->GetGPUVirtualAddress(),
                                          desc->Width, created});
            }
            LogLine(std::string("Vulkan mirror status=") + std::to_string(status) +
                    " " + mirror_error);
        }
    }
    if (desc != nullptr) {
        char line[256] = {};
        std::snprintf(
            line, sizeof(line),
            "ID3D12Device::CreateCommittedResource dimension=%u %llux%ux%u "
            "format=%u hr=0x%08X",
            static_cast<unsigned>(desc->Dimension),
            static_cast<unsigned long long>(desc->Width),
            static_cast<unsigned>(desc->Height),
            static_cast<unsigned>(desc->DepthOrArraySize),
            static_cast<unsigned>(desc->Format), static_cast<unsigned>(hr));
        LogLine(line);
    }
    return hr;
}

void* WrapObject(IUnknown* real, uint32_t slots, REFIID primary_iid) {
    if (real == nullptr) return nullptr;
    auto* object = new ForwardedObject();
    object->real = real;
    object->primary_iid = primary_iid;
    if (!BuildForwardingVTable(real, slots, &object->vtable,
                              &object->thunk_memory)) {
        delete object;
        return real;
    }
    object->vtable[0] = reinterpret_cast<void*>(&ForwardedQueryInterface);
    object->vtable[1] = reinterpret_cast<void*>(&ForwardedAddRef);
    object->vtable[2] = reinterpret_cast<void*>(&ForwardedRelease);
    return object;
}

ID3D12Device* WrapDevice(ID3D12Device* real) {
    auto* object = static_cast<ForwardedObject*>(
        WrapObject(real, kDeviceSlots, __uuidof(ID3D12Device)));
    if (object == nullptr) return nullptr;
    object->vtable[kCreateCommittedResourceSlot] =
        reinterpret_cast<void*>(&OverrideCreateCommittedResource);
    object->vtable[kCreateCommandListSlot] =
        reinterpret_cast<void*>(&OverrideCreateCommandList);
    object->vtable[20 /* CreateRenderTargetView */] =
        reinterpret_cast<void*>(&OverrideCreateRenderTargetView);
    object->vtable[10 /* CreateGraphicsPipelineState */] =
        reinterpret_cast<void*>(&OverrideCreateGraphicsPipelineState);
    object->vtable[8 /* CreateCommandQueue */] =
        reinterpret_cast<void*>(&OverrideCreateCommandQueue);
    object->vtable[14 /* CreateDescriptorHeap */] =
        reinterpret_cast<void*>(&OverrideCreateDescriptorHeap);
    object->vtable[17 /* CreateConstantBufferView */] =
        reinterpret_cast<void*>(&OverrideCreateConstantBufferView);
    object->vtable[18 /* CreateShaderResourceView */] =
        reinterpret_cast<void*>(&OverrideCreateShaderResourceView);
    object->vtable[19 /* CreateUnorderedAccessView */] =
        reinterpret_cast<void*>(&OverrideCreateUnorderedAccessView);
    LogLine("ID3D12Device wrapped (slots=" + std::to_string(kDeviceSlots) + ")");
    return reinterpret_cast<ID3D12Device*>(object);
}

ID3D12GraphicsCommandList* WrapCommandList(ID3D12GraphicsCommandList* real) {
    auto* object = static_cast<ForwardedObject*>(WrapObject(
        real, kCommandListSlots, __uuidof(ID3D12GraphicsCommandList)));
    if (object == nullptr) return nullptr;
    object->vtable[48 /* ClearRenderTargetView */] =
        reinterpret_cast<void*>(&OverrideClearRenderTargetView);
    object->vtable[46 /* OMSetRenderTargets */] =
        reinterpret_cast<void*>(&OverrideOMSetRenderTargets);
    object->vtable[25 /* SetPipelineState */] =
        reinterpret_cast<void*>(&OverrideSetPipelineState);
    object->vtable[12 /* DrawInstanced */] =
        reinterpret_cast<void*>(&OverrideDrawInstanced);
    object->vtable[44 /* IASetVertexBuffers */] =
        reinterpret_cast<void*>(&OverrideIASetVertexBuffers);
    object->vtable[38 /* SetGraphicsRootConstantBufferView */] =
        reinterpret_cast<void*>(&OverrideSetGraphicsRootConstantBufferView);
    object->vtable[32 /* SetGraphicsRootDescriptorTable */] =
        reinterpret_cast<void*>(&OverrideSetGraphicsRootDescriptorTable);
    LogLine("ID3D12GraphicsCommandList wrapped (slots=" +
            std::to_string(kCommandListSlots) + ")");
    return reinterpret_cast<ID3D12GraphicsCommandList*>(object);
}

// First wrapped D3D12 interface of the layer: ID3D12Debug is public and small.
class DebugWrapper final : public ID3D12Debug {
  public:
    explicit DebugWrapper(ID3D12Debug* real) : real_(real) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID3D12Debug)) {
            *out = static_cast<ID3D12Debug*>(this);
            AddRef();
            return S_OK;
        }
        return real_->QueryInterface(riid, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++references_;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (remaining == 0) {
            real_->Release();
            delete this;
        }
        return remaining;
    }
    void STDMETHODCALLTYPE EnableDebugLayer() override {
        LogLine("ID3D12Debug::EnableDebugLayer");
        real_->EnableDebugLayer();
    }

  private:
    ID3D12Debug* real_ = nullptr;
    std::atomic<ULONG> references_{1};
};

} // namespace

extern "C" HRESULT WINAPI D3D12GetDebugInterface(REFIID riid, void** debug) {
    using Fn = HRESULT(WINAPI*)(REFIID, void**);
    const Fn fn = RealProc<Fn>("D3D12GetDebugInterface");
    if (fn == nullptr) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    const HRESULT hr = fn(riid, debug);
    if (SUCCEEDED(hr) && debug != nullptr && *debug != nullptr &&
        riid == __uuidof(ID3D12Debug)) {
        auto* real = static_cast<ID3D12Debug*>(*debug);
        *debug = static_cast<ID3D12Debug*>(new DebugWrapper(real));
        LogLine("D3D12GetDebugInterface wrapped ID3D12Debug");
    }
    return hr;
}

extern "C" HRESULT WINAPI D3D12CreateDevice(IUnknown* adapter,
                                           D3D_FEATURE_LEVEL minimum_feature_level,
                                           REFIID riid, void** device) {
    using Fn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
    const Fn fn = RealProc<Fn>("D3D12CreateDevice");
    if (fn == nullptr) return ProcNotFound();
    const HRESULT hr = fn(adapter, minimum_feature_level, riid, device);
    char level_text[16] = {};
    std::snprintf(level_text, sizeof(level_text), "0x%04X",
                  static_cast<unsigned>(minimum_feature_level));
    char hr_text[16] = {};
    std::snprintf(hr_text, sizeof(hr_text), "0x%08X", static_cast<unsigned>(hr));
    std::string line = std::string("D3D12CreateDevice feature_level=") +
                       level_text + " hr=" + hr_text +
                       " out_pointer=" + (device != nullptr ? "1" : "0") +
                       " returned=" +
                       (device != nullptr && *device != nullptr ? "1" : "0");
    if (adapter != nullptr) {
        IDXGIAdapter* dxgi_adapter = nullptr;
        if (SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(&dxgi_adapter))) &&
            dxgi_adapter != nullptr) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(dxgi_adapter->GetDesc(&desc))) {
                char name[512] = {};
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name,
                                    sizeof(name), nullptr, nullptr);
                unsigned long long luid = 0;
                std::memcpy(&luid, &desc.AdapterLuid, sizeof(luid));
                line += " adapter=\"" + std::string(name) + "\" luid=0x" +
                        std::to_string(luid);
            }
            dxgi_adapter->Release();
        }
    }
    LogLine(line);
    if (SUCCEEDED(hr) && device != nullptr && *device != nullptr &&
        riid == __uuidof(ID3D12Device)) {
        auto* real = static_cast<ID3D12Device*>(*device);
        *device = WrapDevice(real);
    }
    return hr;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        if (g_state.module != nullptr) FreeLibrary(g_state.module);
        g_state.module = nullptr;
    }
    return TRUE;
}
