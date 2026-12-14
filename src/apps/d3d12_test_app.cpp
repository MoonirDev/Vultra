// Minimal D3D12 app used to validate the Vultra D3D12 pass-through proxy.
//
// It enumerates the first adapter, creates a D3D12 device, a direct queue and a
// command allocator, prints the result and exits. No window or rendering yet -
// this is the first increment of the D3D12 line.

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <cstdio>

int main() {
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        std::printf("CreateDXGIFactory1 failed\n");
        return 1;
    }
    IDXGIAdapter1* adapter = nullptr;
    factory->EnumAdapters1(0, &adapter);
    if (adapter != nullptr) {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        std::printf("adapter=%ls\n", desc.Description);
    }
    ID3D12Device* device = nullptr;
    const HRESULT device_hr = D3D12CreateDevice(
        adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
    std::printf("device hr=0x%08X device=%p\n", static_cast<unsigned>(device_hr),
                static_cast<void*>(device));
    int exit_code = 0;
    ID3D12CommandQueue* queue = nullptr;
    if (device != nullptr) {
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        const HRESULT queue_hr = device->CreateCommandQueue(&queue_desc,
                                                           IID_PPV_ARGS(&queue));
        std::printf("queue hr=0x%08X queue=%p\n",
                    static_cast<unsigned>(queue_hr), static_cast<void*>(queue));
        if (FAILED(queue_hr)) exit_code = 1;
        ID3D12CommandAllocator* allocator = nullptr;
        const HRESULT allocator_hr = device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
        std::printf("allocator hr=0x%08X\n", static_cast<unsigned>(allocator_hr));
        if (FAILED(allocator_hr)) exit_code = 1;
        if (allocator != nullptr) {
            // Render-target texture, RTV and a clear recorded on the list.
            D3D12_HEAP_PROPERTIES target_heap{};
            target_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC target_desc{};
            target_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            target_desc.Width = 64;
            target_desc.Height = 64;
            target_desc.DepthOrArraySize = 1;
            target_desc.MipLevels = 1;
            target_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            target_desc.SampleDesc.Count = 1;
            target_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear_value{};
            clear_value.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            clear_value.Color[0] = 0.0f;
            clear_value.Color[1] = 0.0f;
            clear_value.Color[2] = 0.0f;
            clear_value.Color[3] = 1.0f;
            ID3D12Resource* target = nullptr;
            const HRESULT target_hr = device->CreateCommittedResource(
                &target_heap, D3D12_HEAP_FLAG_NONE, &target_desc,
                D3D12_RESOURCE_STATE_RENDER_TARGET, &clear_value,
                IID_PPV_ARGS(&target));
            std::printf("target hr=0x%08X target=%p\n",
                        static_cast<unsigned>(target_hr),
                        static_cast<void*>(target));
            if (FAILED(target_hr)) exit_code = 1;
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            heap_desc.NumDescriptors = 1;
            ID3D12DescriptorHeap* rtv_heap = nullptr;
            device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&rtv_heap));
            D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle{};
            if (rtv_heap != nullptr && target != nullptr) {
                rtv_handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();
                device->CreateRenderTargetView(target, nullptr, rtv_handle);
            }
            ID3D12GraphicsCommandList* command_list = nullptr;
            const HRESULT list_hr = device->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
                IID_PPV_ARGS(&command_list));
            std::printf("command list hr=0x%08X list=%p\n",
                        static_cast<unsigned>(list_hr),
                        static_cast<void*>(command_list));
            if (FAILED(list_hr)) exit_code = 1;
            if (command_list != nullptr) {
                if (rtv_heap != nullptr) {
                    const float clear_color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
                    command_list->ClearRenderTargetView(rtv_handle, clear_color, 0,
                                                        nullptr);
                    command_list->OMSetRenderTargets(1, &rtv_handle, FALSE,
                                                     nullptr);
                }
                command_list->Close();
                ID3D12CommandList* executed[] = {command_list};
                queue->ExecuteCommandLists(1, executed);
                ID3D12Fence* done_fence = nullptr;
                device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                    IID_PPV_ARGS(&done_fence));
                HANDLE done_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (done_fence != nullptr && done_event != nullptr) {
                    queue->Signal(done_fence, 1);
                    done_fence->SetEventOnCompletion(1, done_event);
                    WaitForSingleObject(done_event, 5000);
                    CloseHandle(done_event);
                }
                if (done_fence != nullptr) done_fence->Release();
                command_list->Release();
            }
            if (rtv_heap != nullptr) rtv_heap->Release();
            if (target != nullptr) target->Release();
            allocator->Release();
        }
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC resource_desc{};
        resource_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        resource_desc.Width = 256;
        resource_desc.Height = 1;
        resource_desc.DepthOrArraySize = 1;
        resource_desc.MipLevels = 1;
        resource_desc.SampleDesc.Count = 1;
        resource_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ID3D12Resource* resource = nullptr;
        const HRESULT resource_hr = device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &resource_desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&resource));
        std::printf("resource hr=0x%08X resource=%p\n",
                    static_cast<unsigned>(resource_hr),
                    static_cast<void*>(resource));
        if (resource != nullptr) resource->Release();
    } else {
        exit_code = 1;
    }
    if (queue != nullptr) queue->Release();
    if (device != nullptr) device->Release();
    if (adapter != nullptr) adapter->Release();
    factory->Release();
    return exit_code;
}
