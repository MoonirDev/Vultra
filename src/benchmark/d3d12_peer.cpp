#include "vultra/benchmark/d3d12_peer.hpp"

#include "benchmark/common.hpp"
#include "vultra/benchmark/report.hpp"

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace vultra::bench {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kTextureWidth = 1024;
constexpr UINT kTextureHeight = 1024;
constexpr UINT kTextureRowPitch = kTextureWidth * 4;
constexpr UINT64 kTransferBytes = static_cast<UINT64>(kTextureWidth) * kTextureHeight * 4;

std::string HrString(HRESULT hr) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned>(hr));
    return buffer;
}

bool Check(HRESULT hr, const char* operation, std::string* error) {
    if (SUCCEEDED(hr)) return true;
    if (error) *error = std::string(operation) + " failed (" + HrString(hr) + ")";
    return false;
}

std::string LuidString(uint64_t luid) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%016llX", static_cast<unsigned long long>(luid));
    return buffer;
}

bool SamePhysicalDevice(const gpu::GpuInfo& left, const gpu::GpuInfo& right) {
    if (left.physical_device == right.physical_device) return true;
    if (left.has_device_uuid && right.has_device_uuid && left.device_uuid == right.device_uuid) return true;
    if (left.has_device_luid && right.has_device_luid && left.device_luid == right.device_luid) return true;
    return false;
}

std::vector<uint8_t> MakePattern(uint32_t seed) {
    std::vector<uint8_t> pattern(static_cast<size_t>(kTransferBytes));
    for (size_t i = 0; i < pattern.size(); ++i) {
        pattern[i] = static_cast<uint8_t>((i * 31u + (i >> 8) * 17u + seed * 131u + 7u) & 0xFFu);
    }
    return pattern;
}

std::wstring WideName(const gpu::GpuInfo& gpu) {
    if (gpu.name.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, gpu.name.c_str(), -1, nullptr, 0);
    if (length <= 0) return {};
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, gpu.name.c_str(), -1, result.data(), length);
    result.resize(static_cast<size_t>(length - 1));
    return result;
}

bool FindAdapter(IDXGIFactory1* factory, const gpu::GpuInfo& gpu, ComPtr<IDXGIAdapter1>& adapter,
                 std::string* error) {
    if (!factory) return false;
    const std::wstring wanted_name = WideName(gpu);
    ComPtr<IDXGIAdapter1> fallback;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> candidate;
        if (factory->EnumAdapters1(i, &candidate) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(candidate->GetDesc1(&desc))) continue;
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;

        if (gpu.has_device_luid) {
            uint64_t luid = 0;
            std::memcpy(&luid, &desc.AdapterLuid, sizeof(luid));
            if (luid == gpu.device_luid) {
                adapter = candidate;
                return true;
            }
        }
        if (!wanted_name.empty() && wanted_name == desc.Description) {
            fallback = candidate;
        }
    }
    if (fallback) {
        adapter = fallback;
        return true;
    }
    if (error) *error = "no DXGI adapter matched " + gpu.name;
    return false;
}

bool GetAdapterLuid(IDXGIAdapter1* adapter, uint64_t* luid) {
    if (!adapter || !luid) return false;
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter->GetDesc1(&desc))) return false;
    std::memcpy(luid, &desc.AdapterLuid, sizeof(*luid));
    return true;
}

bool CreateDevice(IDXGIAdapter1* adapter, ComPtr<ID3D12Device>& device, std::string* error) {
    const HRESULT hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
    if (FAILED(hr)) {
        if (error) *error = "D3D12CreateDevice failed for " + HrString(hr);
        return false;
    }
    return true;
}

D3D12_HEAP_PROPERTIES HeapProperties(D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES props{};
    props.Type = type;
    props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    props.CreationNodeMask = 1;
    props.VisibleNodeMask = 1;
    return props;
}

bool CreateBuffer(ID3D12Device* device, UINT64 size, D3D12_HEAP_TYPE heap_type,
                  D3D12_RESOURCE_STATES initial_state, ComPtr<ID3D12Resource>& resource,
                  std::string* error) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    const auto props = HeapProperties(heap_type);
    const HRESULT hr = device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, initial_state,
                                                       nullptr, IID_PPV_ARGS(&resource));
    if (FAILED(hr)) {
        if (error) *error = "CreateCommittedResource (buffer) failed (" + HrString(hr) + ")";
        return false;
    }
    return true;
}

bool CreateSharedTexture(ID3D12Device* device, ComPtr<ID3D12Resource>& texture, std::string* error) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kTextureWidth;
    desc.Height = kTextureHeight;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER;

    const auto props = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_HEAP_FLAGS flags = D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER;
    const HRESULT hr = device->CreateCommittedResource(&props, flags, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                       nullptr, IID_PPV_ARGS(&texture));
    if (FAILED(hr)) {
        if (error) *error = "CreateCommittedResource (cross-adapter texture) failed (" + HrString(hr) + ")";
        return false;
    }
    return true;
}

void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    list->ResourceBarrier(1, &barrier);
}

void CopyBufferToTexture(ID3D12GraphicsCommandList* list, ID3D12Resource* buffer, ID3D12Resource* texture) {
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = texture;
    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destination.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = buffer;
    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint.Offset = 0;
    source.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    source.PlacedFootprint.Footprint.Width = kTextureWidth;
    source.PlacedFootprint.Footprint.Height = kTextureHeight;
    source.PlacedFootprint.Footprint.Depth = 1;
    source.PlacedFootprint.Footprint.RowPitch = kTextureRowPitch;
    list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
}

void CopyTextureToBuffer(ID3D12GraphicsCommandList* list, ID3D12Resource* texture, ID3D12Resource* buffer) {
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = buffer;
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint.Offset = 0;
    destination.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    destination.PlacedFootprint.Footprint.Width = kTextureWidth;
    destination.PlacedFootprint.Footprint.Height = kTextureHeight;
    destination.PlacedFootprint.Footprint.Depth = 1;
    destination.PlacedFootprint.Footprint.RowPitch = kTextureRowPitch;

    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = texture;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    source.SubresourceIndex = 0;
    list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
}

struct QueueContext {
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    HANDLE event = nullptr;
    UINT64 fence_value = 0;

    ~QueueContext() {
        if (event) CloseHandle(event);
    }
};

bool CreateQueueContext(ID3D12Device* device, QueueContext* context, std::string* error) {
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    queue_desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    if (!Check(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&context->queue)),
               "CreateCommandQueue", error)) {
        return false;
    }
    if (!Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&context->allocator)),
               "CreateCommandAllocator", error)) {
        return false;
    }
    if (!Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, context->allocator.Get(), nullptr,
                                         IID_PPV_ARGS(&context->list)),
               "CreateCommandList", error)) {
        return false;
    }
    if (!Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&context->fence)), "CreateFence",
               error)) {
        return false;
    }
    context->event = CreateEventEx(nullptr, nullptr, 0, EVENT_ALL_ACCESS);
    if (!context->event) {
        if (error) *error = "CreateEventEx failed";
        return false;
    }
    return true;
}

bool ExecuteAndWait(QueueContext& context, std::string* error) {
    if (!Check(context.list->Close(), "Close command list", error)) return false;
    ID3D12CommandList* lists[] = {context.list.Get()};
    context.queue->ExecuteCommandLists(1, lists);
    const UINT64 value = ++context.fence_value;
    if (!Check(context.queue->Signal(context.fence.Get(), value), "Signal fence", error)) return false;
    if (context.fence->GetCompletedValue() < value) {
        if (!Check(context.fence->SetEventOnCompletion(value, context.event), "SetEventOnCompletion", error)) {
            return false;
        }
        if (WaitForSingleObject(context.event, INFINITE) != WAIT_OBJECT_0) {
            if (error) *error = "WaitForSingleObject failed";
            return false;
        }
    }
    if (!Check(context.allocator->Reset(), "Reset command allocator", error)) return false;
    if (!Check(context.list->Reset(context.allocator.Get(), nullptr), "Reset command list", error)) return false;
    return true;
}

bool MapAndFill(ID3D12Resource* resource, const std::vector<uint8_t>& data, std::string* error) {
    void* mapped = nullptr;
    if (!Check(resource->Map(0, nullptr, &mapped), "Map upload buffer", error)) return false;
    std::memcpy(mapped, data.data(), data.size());
    resource->Unmap(0, nullptr);
    return true;
}

bool MapAndCompare(ID3D12Resource* resource, const std::vector<uint8_t>& expected, bool* match,
                   std::string* error) {
    void* mapped = nullptr;
    const D3D12_RANGE range{0, static_cast<SIZE_T>(kTransferBytes)};
    if (!Check(resource->Map(0, &range, &mapped), "Map readback buffer", error)) return false;
    *match = std::memcmp(mapped, expected.data(), expected.size()) == 0;
    const D3D12_RANGE written{0, 0};
    resource->Unmap(0, &written);
    return true;
}

double MebibytesPerSecond(uint64_t bytes, double ms) {
    if (ms <= 0.0) return 0.0;
    return static_cast<double>(bytes) / (ms / 1000.0) / (1024.0 * 1024.0);
}

void CollectDebugMessages(ID3D12Device* device, uint64_t* messages, uint64_t* errors,
                          std::string* first_error) {
    if (!device || !messages || !errors) return;
    ComPtr<ID3D12InfoQueue> queue;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&queue))) || !queue) return;
    const UINT64 count = queue->GetNumStoredMessages();
    *messages += count;
    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T length = 0;
        if (FAILED(queue->GetMessage(i, nullptr, &length)) || length == 0) continue;
        std::vector<uint8_t> storage(length);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
        if (FAILED(queue->GetMessage(i, message, &length))) continue;
        if (message->Severity == D3D12_MESSAGE_SEVERITY_ERROR ||
            message->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) {
            ++*errors;
            if (first_error && first_error->empty() && message->pDescription) {
                *first_error = message->pDescription;
            }
        }
    }
}

} // namespace

D3d12PeerResult RunD3d12PeerProbe(const std::vector<gpu::GpuInfo>& gpus,
                                  const std::vector<uint32_t>& gpu_indices, uint32_t iterations,
                                  bool enable_debug_layer) {
    D3d12PeerResult result;
    result.bytes = kTransferBytes;
    result.iterations = iterations == 0 ? 1 : iterations;
    result.debug_layer_status = enable_debug_layer ? "not_attempted" : "not_requested";

    std::vector<gpu::GpuInfo> selected;
    if (gpu_indices.empty()) {
        for (const auto& gpu : gpus) {
            if (gpu.usable_for_benchmark()) selected.push_back(gpu);
        }
        SortGpusForBenchmark(selected);
        if (selected.size() > 2) selected.resize(2);
    } else {
        for (const uint32_t index : gpu_indices) {
            const auto it = std::find_if(gpus.begin(), gpus.end(),
                                         [&](const gpu::GpuInfo& gpu) { return gpu.index == index; });
            if (it == gpus.end() || !it->usable_for_benchmark()) {
                result.outcome = "unsupported";
                result.error = "requested GPU index " + std::to_string(index) + " is not usable";
                return result;
            }
            selected.push_back(*it);
        }
    }
    if (selected.size() != 2 || selected[0].index == selected[1].index ||
        SamePhysicalDevice(selected[0], selected[1])) {
        result.outcome = "unsupported";
        result.error = "D3D12 cross-adapter probe requires two distinct usable GPUs";
        return result;
    }

    result.source_index = selected[0].index;
    result.destination_index = selected[1].index;
    result.source_name = selected[0].name;
    result.destination_name = selected[1].name;
    result.source_luid = selected[0].has_device_luid ? LuidString(selected[0].device_luid) : "Unavailable";
    result.destination_luid =
        selected[1].has_device_luid ? LuidString(selected[1].device_luid) : "Unavailable";

    struct ComGuard {
        HRESULT result;
        ~ComGuard() {
            if (SUCCEEDED(result)) CoUninitialize();
        }
    };
    ComGuard com_guard{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
    const auto finish = []() {};

    if (enable_debug_layer) {
        result.debug_layer_checked = true;
        ComPtr<ID3D12Debug> debug;
        if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))) || !debug) {
            result.debug_layer_status = "unavailable";
            result.outcome = "setup-failed";
            result.error = "D3D12 debug layer was requested but is unavailable";
            return result;
        }
        debug->EnableDebugLayer();
        result.debug_layer = true;
        result.debug_layer_status = "enabled";
    }

    ComPtr<IDXGIFactory1> factory;
    std::string error;
    if (!Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        finish();
        return result;
    }

    ComPtr<IDXGIAdapter1> source_adapter;
    ComPtr<IDXGIAdapter1> destination_adapter;
    if (!FindAdapter(factory.Get(), selected[0], source_adapter, &error) ||
        !FindAdapter(factory.Get(), selected[1], destination_adapter, &error)) {
        result.outcome = "unsupported";
        result.error = error;
        finish();
        return result;
    }

    uint64_t source_dxgi_luid = 0;
    uint64_t destination_dxgi_luid = 0;
    if (!GetAdapterLuid(source_adapter.Get(), &source_dxgi_luid) ||
        !GetAdapterLuid(destination_adapter.Get(), &destination_dxgi_luid)) {
        result.outcome = "unsupported";
        result.error = "could not read DXGI adapter LUIDs";
        finish();
        return result;
    }
    result.source_dxgi_luid = LuidString(source_dxgi_luid);
    result.destination_dxgi_luid = LuidString(destination_dxgi_luid);
    if (source_adapter.Get() == destination_adapter.Get() || source_dxgi_luid == destination_dxgi_luid) {
        result.outcome = "unsupported";
        result.error = "both GPU indices resolved to the same DXGI adapter";
        finish();
        return result;
    }
    if ((selected[0].has_device_luid && source_dxgi_luid != selected[0].device_luid) ||
        (selected[1].has_device_luid && destination_dxgi_luid != selected[1].device_luid)) {
        result.outcome = "unsupported";
        result.error = "Vulkan and DXGI adapter LUIDs do not match";
        finish();
        return result;
    }

    ComPtr<ID3D12Device> source_device;
    ComPtr<ID3D12Device> destination_device;
    if (!CreateDevice(source_adapter.Get(), source_device, &error) ||
        !CreateDevice(destination_adapter.Get(), destination_device, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        finish();
        return result;
    }

    D3D12_FEATURE_DATA_D3D12_OPTIONS source_options{};
    D3D12_FEATURE_DATA_D3D12_OPTIONS destination_options{};
    if (FAILED(source_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &source_options,
                                                  sizeof(source_options))) ||
        FAILED(destination_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &destination_options,
                                                       sizeof(destination_options)))) {
        result.outcome = "unsupported";
        result.error = "D3D12 feature query failed";
        finish();
        return result;
    }
    result.source_feature_cross_adapter = source_options.CrossAdapterRowMajorTextureSupported;
    result.destination_feature_cross_adapter = destination_options.CrossAdapterRowMajorTextureSupported;
    result.feature_cross_adapter =
        result.source_feature_cross_adapter && result.destination_feature_cross_adapter;

    // FALSE means the device supports copy-only cross-adapter row-major
    // textures; TRUE adds SRV/UAV/RTV support. This probe only copies, so a
    // FALSE bit is compatible with a successful copy path.
    ComPtr<ID3D12Resource> shared_texture;
    if (!CreateSharedTexture(source_device.Get(), shared_texture, &error)) {
        result.outcome = "unsupported";
        result.error = error;
        finish();
        return result;
    }
    HANDLE shared_handle = nullptr;
    const HRESULT handle_result =
        source_device->CreateSharedHandle(shared_texture.Get(), nullptr, GENERIC_ALL, nullptr, &shared_handle);
    if (FAILED(handle_result) || !shared_handle) {
        result.outcome = "unsupported";
        result.error = "CreateSharedHandle failed (" + HrString(handle_result) + ")";
        finish();
        return result;
    }

    ComPtr<ID3D12Resource> destination_texture;
    const HRESULT open_result =
        destination_device->OpenSharedHandle(shared_handle, IID_PPV_ARGS(&destination_texture));
    CloseHandle(shared_handle);
    if (FAILED(open_result) || !destination_texture) {
        result.outcome = "unsupported";
        result.error = "OpenSharedHandle failed (" + HrString(open_result) + ")";
        finish();
        return result;
    }
    result.attempted = true;

    ComPtr<ID3D12Resource> source_buffer;
    ComPtr<ID3D12Resource> destination_buffer;
    ComPtr<ID3D12Resource> source_upload;
    ComPtr<ID3D12Resource> destination_upload;
    ComPtr<ID3D12Resource> source_readback;
    ComPtr<ID3D12Resource> readback;
    QueueContext source_queue;
    QueueContext destination_queue;

    const auto wait_idle = [](QueueContext& context) {
        if (!context.queue || !context.fence || !context.event) return;
        const UINT64 value = ++context.fence_value;
        if (SUCCEEDED(context.queue->Signal(context.fence.Get(), value))) {
            if (context.fence->GetCompletedValue() < value) {
                context.fence->SetEventOnCompletion(value, context.event);
                WaitForSingleObject(context.event, INFINITE);
            }
        }
    };
    const auto cleanup = [&]() {
        wait_idle(source_queue);
        wait_idle(destination_queue);
        source_buffer.Reset();
        destination_buffer.Reset();
        source_upload.Reset();
        destination_upload.Reset();
        source_readback.Reset();
        readback.Reset();
        destination_texture.Reset();
        shared_texture.Reset();
    };

    if (!CreateBuffer(source_device.Get(), kTransferBytes, D3D12_HEAP_TYPE_DEFAULT,
                      D3D12_RESOURCE_STATE_COPY_DEST, source_buffer, &error) ||
        !CreateBuffer(destination_device.Get(), kTransferBytes, D3D12_HEAP_TYPE_DEFAULT,
                      D3D12_RESOURCE_STATE_COPY_DEST, destination_buffer, &error) ||
        !CreateBuffer(source_device.Get(), kTransferBytes, D3D12_HEAP_TYPE_UPLOAD,
                      D3D12_RESOURCE_STATE_GENERIC_READ, source_upload, &error) ||
        !CreateBuffer(destination_device.Get(), kTransferBytes, D3D12_HEAP_TYPE_UPLOAD,
                      D3D12_RESOURCE_STATE_GENERIC_READ, destination_upload, &error) ||
        !CreateBuffer(source_device.Get(), kTransferBytes, D3D12_HEAP_TYPE_READBACK,
                      D3D12_RESOURCE_STATE_COPY_DEST, source_readback, &error) ||
        !CreateBuffer(destination_device.Get(), kTransferBytes, D3D12_HEAP_TYPE_READBACK,
                      D3D12_RESOURCE_STATE_COPY_DEST, readback, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        finish();
        return result;
    }

    if (!CreateQueueContext(source_device.Get(), &source_queue, &error) ||
        !CreateQueueContext(destination_device.Get(), &destination_queue, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        finish();
        return result;
    }

    const std::vector<uint8_t> warmup_pattern = MakePattern(0);
    if (!MapAndFill(source_upload.Get(), warmup_pattern, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        finish();
        return result;
    }

    source_queue.list->CopyBufferRegion(source_buffer.Get(), 0, source_upload.Get(), 0, kTransferBytes);
    Transition(source_queue.list.Get(), source_buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (!ExecuteAndWait(source_queue, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        cleanup();
        finish();
        return result;
    }
    result.setup_complete = true;

    auto source_write = [&]() -> bool {
        CopyBufferToTexture(source_queue.list.Get(), source_buffer.Get(), shared_texture.Get());
        return ExecuteAndWait(source_queue, &error);
    };
    auto destination_read = [&]() -> bool {
        CopyTextureToBuffer(destination_queue.list.Get(), destination_texture.Get(), destination_buffer.Get());
        return ExecuteAndWait(destination_queue, &error);
    };
    auto verify_shared_texture = [&](const std::vector<uint8_t>& expected, bool* match) -> bool {
        CopyTextureToBuffer(source_queue.list.Get(), shared_texture.Get(), source_readback.Get());
        if (!ExecuteAndWait(source_queue, &error)) return false;
        return MapAndCompare(source_readback.Get(), expected, match, &error);
    };
    auto verify_destination_buffer = [&](const std::vector<uint8_t>& expected, bool* match) -> bool {
        Transition(destination_queue.list.Get(), destination_buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        destination_queue.list->CopyBufferRegion(readback.Get(), 0, destination_buffer.Get(), 0, kTransferBytes);
        Transition(destination_queue.list.Get(), destination_buffer.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                   D3D12_RESOURCE_STATE_COPY_DEST);
        if (!ExecuteAndWait(destination_queue, &error)) return false;
        return MapAndCompare(readback.Get(), expected, match, &error);
    };

    if (!source_write() || !destination_read()) {
        result.outcome = "failed";
        result.error = error;
        cleanup();
        finish();
        return result;
    }
    result.cross_adapter_supported = true;
    result.warmup_iterations = 1;

    // Poison both ends after warm-up so a no-op measured copy cannot pass on
    // warm-up data.
    std::vector<uint8_t> poison(static_cast<size_t>(kTransferBytes), 0xA5);
    if (!MapAndFill(source_upload.Get(), poison, &error) ||
        !MapAndFill(destination_upload.Get(), poison, &error)) {
        result.outcome = "failed";
        result.error = error;
        cleanup();
        finish();
        return result;
    }

    CopyBufferToTexture(source_queue.list.Get(), source_upload.Get(), shared_texture.Get());
    if (!ExecuteAndWait(source_queue, &error)) {
        result.outcome = "failed";
        result.error = error;
        cleanup();
        finish();
        return result;
    }

    destination_queue.list->CopyBufferRegion(destination_buffer.Get(), 0, destination_upload.Get(), 0,
                                             kTransferBytes);
    if (!ExecuteAndWait(destination_queue, &error)) {
        result.outcome = "failed";
        result.error = error;
        cleanup();
        finish();
        return result;
    }

    bool poison_match = false;
    if (!verify_shared_texture(poison, &poison_match) || !poison_match) {
        result.outcome = "failed";
        result.error = "shared texture poison verification failed";
        if (!error.empty()) result.error += ": " + error;
        cleanup();
        finish();
        return result;
    }
    if (!verify_destination_buffer(poison, &poison_match) || !poison_match) {
        result.outcome = "failed";
        result.error = "destination buffer poison verification failed";
        if (!error.empty()) result.error += ": " + error;
        cleanup();
        finish();
        return result;
    }
    result.poison_verified = true;

    std::vector<double> write_times;
    std::vector<double> read_times;
    std::vector<double> total_times;
    write_times.reserve(result.iterations);
    read_times.reserve(result.iterations);
    total_times.reserve(result.iterations);

    for (uint32_t i = 0; i < result.iterations; ++i) {
        const std::vector<uint8_t> pattern = MakePattern(i + 1);
        if (!MapAndFill(source_upload.Get(), pattern, &error)) {
            result.outcome = "failed";
            result.error = error;
            cleanup();
            finish();
            return result;
        }
        Transition(source_queue.list.Get(), source_buffer.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                   D3D12_RESOURCE_STATE_COPY_DEST);
        source_queue.list->CopyBufferRegion(source_buffer.Get(), 0, source_upload.Get(), 0, kTransferBytes);
        Transition(source_queue.list.Get(), source_buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (!ExecuteAndWait(source_queue, &error)) {
            result.outcome = "failed";
            result.error = error;
            cleanup();
            finish();
            return result;
        }

        const double start = NowMs();
        if (!source_write()) {
            result.outcome = "failed";
            result.error = error;
            cleanup();
            finish();
            return result;
        }
        const double write_end = NowMs();
        if (!destination_read()) {
            result.outcome = "failed";
            result.error = error;
            cleanup();
            finish();
            return result;
        }
        const double end = NowMs();
        write_times.push_back(write_end - start);
        read_times.push_back(end - write_end);
        total_times.push_back(end - start);
        result.completed_iterations = i + 1;

        bool shared_match = false;
        bool destination_match = false;
        if (!verify_shared_texture(pattern, &shared_match) || !shared_match) {
            result.outcome = "failed";
            result.error = "shared texture content mismatch at iteration " + std::to_string(i + 1);
            if (!error.empty()) result.error += ": " + error;
            cleanup();
            finish();
            return result;
        }
        if (!verify_destination_buffer(pattern, &destination_match) || !destination_match) {
            result.outcome = "failed";
            result.error = "destination content mismatch at iteration " + std::to_string(i + 1);
            if (!error.empty()) result.error += ": " + error;
            cleanup();
            finish();
            return result;
        }
        result.verified_iterations = i + 1;
    }
    result.content_match = result.verified_iterations == result.iterations;

    if (!write_times.empty()) {
        result.write_median_ms = Median(write_times);
        result.read_median_ms = Median(read_times);
        result.total_median_ms = Median(total_times);
        result.write_mib_per_s = MebibytesPerSecond(kTransferBytes, result.write_median_ms);
        result.read_mib_per_s = MebibytesPerSecond(kTransferBytes, result.read_median_ms);
        result.mib_per_s = MebibytesPerSecond(kTransferBytes, result.total_median_ms);
    }
    if (result.debug_layer) {
        CollectDebugMessages(source_device.Get(), &result.debug_messages, &result.debug_errors,
                             &result.debug_first_error);
        CollectDebugMessages(destination_device.Get(), &result.debug_messages, &result.debug_errors,
                             &result.debug_first_error);
    }
    result.success = result.content_match && result.debug_errors == 0;
    result.outcome = result.success ? "d3d12-cross-adapter-validated" : "failed";
    if (!result.content_match) {
        result.error = "destination content does not match the source pattern";
    } else if (result.debug_errors != 0) {
        result.error = "D3D12 debug layer reported " + std::to_string(result.debug_errors) + " error(s)";
    }

    cleanup();
    finish();
    return result;
}

json::Value D3d12PeerToJson(const D3d12PeerResult& result, const std::string& build,
                            const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_bridge_peer_d3d12");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("attempted", result.attempted);
    root.Set("setup_complete", result.setup_complete);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("source_index", result.source_index);
    root.Set("source_name", result.source_name);
    root.Set("source_luid", result.source_luid);
    root.Set("source_dxgi_luid", result.source_dxgi_luid);
    root.Set("destination_index", result.destination_index);
    root.Set("destination_name", result.destination_name);
    root.Set("destination_luid", result.destination_luid);
    root.Set("destination_dxgi_luid", result.destination_dxgi_luid);
    root.Set("mechanism", result.attempted ? "d3d12-cross-adapter" : "none");
    root.Set("pair_kind", result.attempted ? "cross-physical-device" : "none");
    root.Set("handle_type", result.attempted ? "D3D12_SHARED_TEXTURE" : "none");
    root.Set("source_cross_adapter_srv_uav", result.source_feature_cross_adapter);
    root.Set("destination_cross_adapter_srv_uav", result.destination_feature_cross_adapter);
    root.Set("feature_cross_adapter", result.feature_cross_adapter);
    root.Set("cross_adapter_supported", result.cross_adapter_supported);
    root.Set("poison_verified", result.poison_verified);
    root.Set("verified_iterations", result.verified_iterations);
    root.Set("d3d12_debug_layer", result.debug_layer);
    root.Set("d3d12_debug_layer_checked", result.debug_layer_checked);
    root.Set("d3d12_debug_layer_status", result.debug_layer_status);
    root.Set("debug_messages", static_cast<double>(result.debug_messages));
    root.Set("debug_errors", static_cast<double>(result.debug_errors));
    root.Set("debug_first_error", result.debug_first_error);
    root.Set("iterations", result.iterations);
    root.Set("completed_iterations", result.completed_iterations);
    root.Set("warmup_iterations", result.warmup_iterations);
    root.Set("bytes", static_cast<double>(result.bytes));
    root.Set("write_median_ms", result.write_median_ms);
    root.Set("read_median_ms", result.read_median_ms);
    root.Set("total_median_ms", result.total_median_ms);
    root.Set("write_mib_per_s", result.write_mib_per_s);
    root.Set("read_mib_per_s", result.read_mib_per_s);
    root.Set("mib_per_s", result.mib_per_s);
    root.Set("content_match", result.content_match);
    root.Set("error", result.error);
    root.Set("note",
             "D3D12 cross-adapter shared row-major Texture2D. Microsoft documents cross-adapter resources as "
             "system-memory-backed; this is direct cross-adapter sharing, not peer VRAM and not a Vulkan transfer.");
    return root;
}

} // namespace vultra::bench
