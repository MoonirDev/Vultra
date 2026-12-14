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
    ID3D12Debug* debug = nullptr;
    const HRESULT debug_hr = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
    std::printf("debug interface hr=0x%08X ptr=%p\n",
                static_cast<unsigned>(debug_hr), static_cast<void*>(debug));
    if (debug != nullptr) {
        // The debug layer itself may not be installed here; retrieving the
        // interface is enough to show the Vultra layer wraps it.
        debug->Release();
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
        if (allocator != nullptr) allocator->Release();
    } else {
        exit_code = 1;
    }
    if (queue != nullptr) queue->Release();
    if (device != nullptr) device->Release();
    if (adapter != nullptr) adapter->Release();
    factory->Release();
    return exit_code;
}
