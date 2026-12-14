// Minimal D3D12 app used to validate the Vultra D3D12 pass-through proxy.
//
// It enumerates the first adapter, creates a D3D12 device, a direct queue and a
// command allocator, prints the result and exits. No window or rendering yet -
// this is the first increment of the D3D12 line.

#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

LRESULT CALLBACK TestWindowProc(HWND window, UINT message, WPARAM wparam,
                                 LPARAM lparam) {
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

int main() {
    // Opt-in delay so a harness can inspect the loaded modules.
    if (GetEnvironmentVariableA("VULTRA_D3D12_START_DELAY", nullptr, 0) > 0) {
        Sleep(3000);
    }
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = TestWindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"VultraD3d12App";
    RegisterClassW(&window_class);
    HWND window = CreateWindowExW(0, window_class.lpszClassName,
                                  L"Vultra D3D12", WS_OVERLAPPEDWINDOW, 0, 0,
                                  256, 256, nullptr, nullptr,
                                  window_class.hInstance, nullptr);
    if (window == nullptr) {
        std::printf("window creation failed\n");
        return 1;
    }
    char debug_text[8] = {};
    if (GetEnvironmentVariableA("VULTRA_D3D12_DEBUG", debug_text, 8) > 0 &&
        debug_text[0] == '1') {
        ID3D12Debug* debug = nullptr;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))) && debug != nullptr) {
            debug->EnableDebugLayer();
            debug->Release();
            std::printf("debug layer enabled\n");
        } else {
            std::printf("debug layer unavailable\n");
        }
    }
    IDXGIFactory2* factory = nullptr;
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
            // Pipeline first: the layer translates its VS/PS when it is
            // created, and the RTV creation below triggers the Vulkan draw.
            ID3D12RootSignature* root_signature = nullptr;
            ID3D12PipelineState* pipeline = nullptr;
            {
                D3D12_DESCRIPTOR_RANGE descriptor_range{};
                descriptor_range.RangeType =
                    D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
                descriptor_range.NumDescriptors = 1;
                descriptor_range.BaseShaderRegister = 0;
                descriptor_range.RegisterSpace = 0;
                descriptor_range.OffsetInDescriptorsFromTableStart = 0;
                D3D12_ROOT_PARAMETER root_parameter{};
                root_parameter.ParameterType =
                    D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                root_parameter.DescriptorTable.NumDescriptorRanges = 1;
                root_parameter.DescriptorTable.pDescriptorRanges =
                    &descriptor_range;
                root_parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                D3D12_DESCRIPTOR_RANGE srv_range{};
                srv_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                srv_range.NumDescriptors = 1;
                srv_range.BaseShaderRegister = 0;
                srv_range.OffsetInDescriptorsFromTableStart = 0;
                D3D12_ROOT_PARAMETER srv_parameter{};
                srv_parameter.ParameterType =
                    D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                srv_parameter.DescriptorTable.NumDescriptorRanges = 1;
                srv_parameter.DescriptorTable.pDescriptorRanges = &srv_range;
                srv_parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                D3D12_ROOT_SIGNATURE_DESC root_desc{};
                D3D12_DESCRIPTOR_RANGE uav_range{};
                uav_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                uav_range.NumDescriptors = 1;
                uav_range.BaseShaderRegister = 1;
                uav_range.OffsetInDescriptorsFromTableStart = 0;
                D3D12_ROOT_PARAMETER uav_parameter{};
                uav_parameter.ParameterType =
                    D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                uav_parameter.DescriptorTable.NumDescriptorRanges = 1;
                uav_parameter.DescriptorTable.pDescriptorRanges = &uav_range;
                uav_parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                D3D12_ROOT_PARAMETER root_parameters[3] = {root_parameter,
                                                          srv_parameter,
                                                          uav_parameter};
                D3D12_STATIC_SAMPLER_DESC static_sampler{};
                static_sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
                static_sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                static_sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                static_sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                static_sampler.ShaderRegister = 0;
                static_sampler.RegisterSpace = 0;
                static_sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
                static_sampler.MaxLOD = D3D12_FLOAT32_MAX;
                root_desc.NumParameters = 3;
                root_desc.pParameters = root_parameters;
                root_desc.NumStaticSamplers = 1;
                root_desc.pStaticSamplers = &static_sampler;
                root_desc.Flags =
                    D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
                ID3DBlob* signature_blob = nullptr;
                ID3DBlob* signature_error = nullptr;
                D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1,
                                            &signature_blob, &signature_error);
                if (signature_blob != nullptr) {
                    device->CreateRootSignature(
                        0, signature_blob->GetBufferPointer(),
                        signature_blob->GetBufferSize(),
                        IID_PPV_ARGS(&root_signature));
                    signature_blob->Release();
                }
                std::string hlsl_source =
                    "cbuffer cb0 : register(b0) { float4 offset; };\n"
                    "struct VSIn { float3 pos : POSITION; float4 color : COLOR; };\n"
                    "struct VSOut { float4 pos : SV_POSITION; float4 color : COLOR; float2 uv : TEXCOORD0; };\n"
                    "VSOut VSMain(VSIn input) {\n"
                    "  VSOut output;\n"
                    "  output.pos = float4(input.pos + offset.xyz, 1.0);\n"
                    "  output.color = input.color;\n"
                    "  output.uv = (input.pos.xy + 1.0) * 0.5;\n"
                    "  return output;\n"
                    "}\n";
                char uav_variant[8] = {};
                const int uav_mode =
                    GetEnvironmentVariableA("VULTRA_D3D12_PS_UAV", uav_variant, 8) > 0
                        ? std::atoi(uav_variant)
                        : 0;
                if (uav_mode > 0) {
                    hlsl_source += "RWTexture2D<float4> u0 : register(u1);\n";
                }
                if (uav_mode == 1) {
                    hlsl_source +=
                        "float4 PSMain(VSOut input) : SV_TARGET {\n"
                        "  u0[int2(0, 0)] = float4(1.0, 0.0, 0.0, 1.0);\n"
                        "  return float4(1.0, 0.0, 0.0, 1.0);\n"
                        "}\n";
                } else if (uav_mode == 2) {
                    hlsl_source +=
                        "void PSMain(VSOut input) {\n"
                        "  u0[int2(0, 0)] = float4(1.0, 0.0, 0.0, 1.0);\n"
                        "}\n";
                } else {
                    hlsl_source +=
                        "Texture2D t0 : register(t0);\n"
                        "SamplerState s0 : register(s0);\n"
                        "float4 PSMain(VSOut input) : SV_TARGET {\n"
                        "  return input.color * t0.SampleLevel(s0, input.uv, 0.0);\n"
                        "}\n";
                }
                const char* hlsl = hlsl_source.c_str();
                ID3DBlob* vs_blob = nullptr;
                ID3DBlob* ps_blob = nullptr;
                D3DCompile(hlsl, std::strlen(hlsl), "draw.hlsl", nullptr, nullptr,
                           "VSMain", "vs_5_0", 0, 0, &vs_blob, nullptr);
                D3DCompile(hlsl, std::strlen(hlsl), "draw.hlsl", nullptr, nullptr,
                           "PSMain", "ps_5_0", 0, 0, &ps_blob, nullptr);
                if (vs_blob != nullptr && ps_blob != nullptr &&
                    root_signature != nullptr) {
                    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc{};
                    pso_desc.pRootSignature = root_signature;
                    pso_desc.VS = {vs_blob->GetBufferPointer(),
                                   vs_blob->GetBufferSize()};
                    pso_desc.PS = {ps_blob->GetBufferPointer(),
                                   ps_blob->GetBufferSize()};
                    const D3D12_INPUT_ELEMENT_DESC input_elements[] = {
                        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12,
                         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
                    pso_desc.InputLayout = {input_elements,
                                            static_cast<UINT>(std::size(input_elements))};
                    pso_desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                    pso_desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                    pso_desc.RasterizerState.DepthClipEnable = TRUE;
                    pso_desc.BlendState.RenderTarget[0].RenderTargetWriteMask =
                        D3D12_COLOR_WRITE_ENABLE_ALL;
                    pso_desc.SampleMask = UINT_MAX;
                    pso_desc.PrimitiveTopologyType =
                        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                    pso_desc.NumRenderTargets = 1;
                    pso_desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
                    pso_desc.SampleDesc.Count = 1;
                    const HRESULT pso_hr = device->CreateGraphicsPipelineState(
                        &pso_desc, IID_PPV_ARGS(&pipeline));
                    std::printf("pipeline hr=0x%08X pipeline=%p\n",
                                static_cast<unsigned>(pso_hr),
                                static_cast<void*>(pipeline));
                    if (FAILED(pso_hr)) {
                        ID3D12InfoQueue* info_queue = nullptr;
                        if (SUCCEEDED(device->QueryInterface(
                                IID_PPV_ARGS(&info_queue))) &&
                            info_queue != nullptr) {
                            const UINT64 stored = info_queue->GetNumStoredMessages();
                            for (UINT64 i = 0; i < stored && i < 8; ++i) {
                                SIZE_T length = 0;
                                info_queue->GetMessage(i, nullptr, &length);
                                std::vector<char> buffer(length);
                                auto* message = reinterpret_cast<D3D12_MESSAGE*>(buffer.data());
                                if (SUCCEEDED(info_queue->GetMessage(i, message, &length))) {
                                    std::printf("d3d12: %s\n", message->pDescription);
                                }
                            }
                            info_queue->Release();
                        }
                    }
                }
                if (vs_blob != nullptr) vs_blob->Release();
                if (ps_blob != nullptr) ps_blob->Release();
            }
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
            // Vertex buffer: a full-screen triangle with per-vertex colors.
            ID3D12Resource* vertex_buffer = nullptr;
            D3D12_VERTEX_BUFFER_VIEW vertex_view{};
            {
                struct Vertex { float position[3]; float color[4]; };
                const Vertex vertices[3] = {
                    {{-1.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
                    {{3.0f, -1.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
                    {{-1.0f, 3.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}}};
                D3D12_HEAP_PROPERTIES vb_heap{};
                vb_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                D3D12_RESOURCE_DESC vb_desc{};
                vb_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                vb_desc.Width = sizeof(vertices);
                vb_desc.Height = 1;
                vb_desc.DepthOrArraySize = 1;
                vb_desc.MipLevels = 1;
                vb_desc.SampleDesc.Count = 1;
                vb_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                if (SUCCEEDED(device->CreateCommittedResource(
                        &vb_heap, D3D12_HEAP_FLAG_NONE, &vb_desc,
                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                        IID_PPV_ARGS(&vertex_buffer)))) {
                    void* mapped = nullptr;
                    if (SUCCEEDED(vertex_buffer->Map(0, nullptr, &mapped))) {
                        std::memcpy(mapped, vertices, sizeof(vertices));
                        vertex_buffer->Unmap(0, nullptr);
                    }
                    vertex_view.BufferLocation =
                        vertex_buffer->GetGPUVirtualAddress();
                    vertex_view.SizeInBytes = sizeof(vertices);
                    vertex_view.StrideInBytes = sizeof(Vertex);
                }
            }
            // Constant buffer bound through a descriptor table.
            ID3D12DescriptorHeap* descriptor_heap = nullptr;
            {
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                heap_desc.NumDescriptors = 3;
                heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                device->CreateDescriptorHeap(&heap_desc,
                                             IID_PPV_ARGS(&descriptor_heap));
            }
            // Constant buffer bound through a root CBV.
            ID3D12Resource* constant_buffer = nullptr;
            {
                D3D12_HEAP_PROPERTIES cb_heap{};
                cb_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                D3D12_RESOURCE_DESC cb_desc{};
                cb_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                cb_desc.Width = 256;
                cb_desc.Height = 1;
                cb_desc.DepthOrArraySize = 1;
                cb_desc.MipLevels = 1;
                cb_desc.SampleDesc.Count = 1;
                cb_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                if (SUCCEEDED(device->CreateCommittedResource(
                        &cb_heap, D3D12_HEAP_FLAG_NONE, &cb_desc,
                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                        IID_PPV_ARGS(&constant_buffer)))) {
                    const float offset[4] = {0.25f, -0.75f, 0.0f, 0.0f};
                    void* mapped = nullptr;
                    if (SUCCEEDED(constant_buffer->Map(0, nullptr, &mapped))) {
                        std::memcpy(mapped, offset, sizeof(offset));
                        constant_buffer->Unmap(0, nullptr);
                    }
                }
            }
            if (constant_buffer != nullptr && descriptor_heap != nullptr) {
                D3D12_CONSTANT_BUFFER_VIEW_DESC cbv_desc{};
                cbv_desc.BufferLocation =
                    constant_buffer->GetGPUVirtualAddress();
                cbv_desc.SizeInBytes = 256;
                device->CreateConstantBufferView(
                    &cbv_desc,
                    descriptor_heap->GetCPUDescriptorHandleForHeapStart());
            }
            // A UAV texture the pixel shader writes.
            ID3D12Resource* uav_resource = nullptr;
            D3D12_RESOURCE_DESC uav_desc{};
            uav_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            uav_desc.Width = 2;
            uav_desc.Height = 2;
            uav_desc.DepthOrArraySize = 1;
            uav_desc.MipLevels = 1;
            uav_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            uav_desc.SampleDesc.Count = 1;
            uav_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            {
                D3D12_HEAP_PROPERTIES uav_heap{};
                uav_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                device->CreateCommittedResource(
                    &uav_heap, D3D12_HEAP_FLAG_NONE, &uav_desc,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                    IID_PPV_ARGS(&uav_resource));
            }
            // A small texture with known contents, bound through an SRV.
            ID3D12Resource* texture_resource = nullptr;
            {
                D3D12_HEAP_PROPERTIES texture_heap{};
                texture_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC texture_desc{};
                texture_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                texture_desc.Width = 2;
                texture_desc.Height = 2;
                texture_desc.DepthOrArraySize = 1;
                texture_desc.MipLevels = 1;
                texture_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                texture_desc.SampleDesc.Count = 1;
                const HRESULT texture_hr = device->CreateCommittedResource(
                    &texture_heap, D3D12_HEAP_FLAG_NONE, &texture_desc,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                    IID_PPV_ARGS(&texture_resource));
                std::printf("texture hr=0x%08X texture=%p\n",
                            static_cast<unsigned>(texture_hr),
                            static_cast<void*>(texture_resource));
                D3D12_HEAP_PROPERTIES upload_heap{};
                upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                D3D12_RESOURCE_DESC upload_desc{};
                upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                upload_desc.Width = 16;
                upload_desc.Height = 1;
                upload_desc.DepthOrArraySize = 1;
                upload_desc.MipLevels = 1;
                upload_desc.SampleDesc.Count = 1;
                upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                ID3D12Resource* upload = nullptr;
                if (texture_resource != nullptr &&
                    SUCCEEDED(device->CreateCommittedResource(
                        &upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc,
                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                        IID_PPV_ARGS(&upload)))) {
                    const unsigned char texels[16] = {
                        255, 0, 0, 255, 0, 255, 0, 255,
                        0, 0, 255, 255, 255, 255, 0, 255};
                    void* mapped = nullptr;
                    if (SUCCEEDED(upload->Map(0, nullptr, &mapped))) {
                        std::memcpy(mapped, texels, sizeof(texels));
                        upload->Unmap(0, nullptr);
                    }
                    ID3D12CommandAllocator* copy_allocator = nullptr;
                    ID3D12GraphicsCommandList* copy_list = nullptr;
                    device->CreateCommandAllocator(
                        D3D12_COMMAND_LIST_TYPE_DIRECT,
                        IID_PPV_ARGS(&copy_allocator));
                    device->CreateCommandList(
                        0, D3D12_COMMAND_LIST_TYPE_DIRECT, copy_allocator,
                        nullptr, IID_PPV_ARGS(&copy_list));
                    D3D12_TEXTURE_COPY_LOCATION source{};
                    source.pResource = upload;
                    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    source.PlacedFootprint.Footprint.Format =
                        DXGI_FORMAT_R8G8B8A8_UNORM;
                    source.PlacedFootprint.Footprint.Width = 2;
                    source.PlacedFootprint.Footprint.Height = 2;
                    source.PlacedFootprint.Footprint.Depth = 1;
                    source.PlacedFootprint.Footprint.RowPitch = 8;
                    D3D12_TEXTURE_COPY_LOCATION destination{};
                    destination.pResource = texture_resource;
                    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    copy_list->CopyTextureRegion(&destination, 0, 0, 0, &source,
                                                 nullptr);
                    copy_list->Close();
                    ID3D12CommandList* copy_lists[] = {copy_list};
                    queue->ExecuteCommandLists(1, copy_lists);
                    ID3D12Fence* copy_fence = nullptr;
                    device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                        IID_PPV_ARGS(&copy_fence));
                    HANDLE copy_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                    if (copy_fence != nullptr && copy_event != nullptr) {
                        queue->Signal(copy_fence, 3);
                        copy_fence->SetEventOnCompletion(3, copy_event);
                        WaitForSingleObject(copy_event, 5000);
                        CloseHandle(copy_event);
                    }
                    if (copy_fence != nullptr) copy_fence->Release();
                    copy_list->Release();
                    copy_allocator->Release();
                    upload->Release();
                }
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
                    if (pipeline != nullptr) {
                        command_list->SetPipelineState(pipeline);
                        const D3D12_VIEWPORT viewport{0.0f, 0.0f, 64.0f, 64.0f,
                                                     0.0f, 1.0f};
                        const D3D12_RECT scissor{0, 0, 64, 64};
                        command_list->RSSetViewports(1, &viewport);
                        command_list->RSSetScissorRects(1, &scissor);
                        command_list->IASetPrimitiveTopology(
                            D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                        if (vertex_buffer != nullptr) {
                            command_list->IASetVertexBuffers(0, 1, &vertex_view);
                            if (constant_buffer != nullptr &&
                                descriptor_heap != nullptr) {
                                command_list->SetGraphicsRootSignature(
                                    root_signature);
                                command_list->SetGraphicsRootDescriptorTable(
                                    0, descriptor_heap
                                           ->GetGPUDescriptorHandleForHeapStart());
                                if (texture_resource != nullptr) {
                                    D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
                                    srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                                    srv_desc.ViewDimension =
                                        D3D12_SRV_DIMENSION_TEXTURE2D;
                                    srv_desc.Shader4ComponentMapping =
                                        D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                                    srv_desc.Texture2D.MipLevels = 1;
                                    const UINT increment =
                                        device->GetDescriptorHandleIncrementSize(
                                            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                                    D3D12_CPU_DESCRIPTOR_HANDLE srv_handle =
                                        descriptor_heap
                                            ->GetCPUDescriptorHandleForHeapStart();
                                    srv_handle.ptr += increment;
                                    device->CreateShaderResourceView(
                                        texture_resource, &srv_desc, srv_handle);
                                    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu =
                                        descriptor_heap
                                            ->GetGPUDescriptorHandleForHeapStart();
                                    srv_gpu.ptr += increment;
                                    command_list->SetGraphicsRootDescriptorTable(
                                        1, srv_gpu);
                                }
                                if (uav_resource != nullptr) {
                                    D3D12_UNORDERED_ACCESS_VIEW_DESC uav_view{};
                                    uav_view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                                    uav_view.ViewDimension =
                                        D3D12_UAV_DIMENSION_TEXTURE2D;
                                    const UINT increment =
                                        device->GetDescriptorHandleIncrementSize(
                                            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                                    D3D12_CPU_DESCRIPTOR_HANDLE uav_handle =
                                        descriptor_heap
                                            ->GetCPUDescriptorHandleForHeapStart();
                                    uav_handle.ptr += 2 * increment;
                                    device->CreateUnorderedAccessView(
                                        uav_resource, nullptr, &uav_view,
                                        uav_handle);
                                    D3D12_GPU_DESCRIPTOR_HANDLE uav_gpu =
                                        descriptor_heap
                                            ->GetGPUDescriptorHandleForHeapStart();
                                    uav_gpu.ptr += 2 * increment;
                                    command_list->SetGraphicsRootDescriptorTable(
                                        2, uav_gpu);
                                }
                            }
                        }
                        command_list->DrawInstanced(3, 1, 0, 0);
                    }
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

                // Read the render target back and report its checksum so it
                // can be compared with the layer translated Vulkan checksum.
                D3D12_HEAP_PROPERTIES read_heap{};
                read_heap.Type = D3D12_HEAP_TYPE_READBACK;
                D3D12_RESOURCE_DESC read_desc{};
                read_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                read_desc.Width = 64 * 64 * 4;
                read_desc.Height = 1;
                read_desc.DepthOrArraySize = 1;
                read_desc.MipLevels = 1;
                read_desc.SampleDesc.Count = 1;
                read_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                ID3D12Resource* readback = nullptr;
                if (SUCCEEDED(device->CreateCommittedResource(
                        &read_heap, D3D12_HEAP_FLAG_NONE, &read_desc,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                        IID_PPV_ARGS(&readback)))) {
                    ID3D12CommandAllocator* copy_allocator = nullptr;
                    ID3D12GraphicsCommandList* copy_list = nullptr;
                    device->CreateCommandAllocator(
                        D3D12_COMMAND_LIST_TYPE_DIRECT,
                        IID_PPV_ARGS(&copy_allocator));
                    device->CreateCommandList(
                        0, D3D12_COMMAND_LIST_TYPE_DIRECT, copy_allocator, nullptr,
                        IID_PPV_ARGS(&copy_list));
                    D3D12_RESOURCE_BARRIER barrier{};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = target;
                    barrier.Transition.StateBefore =
                        D3D12_RESOURCE_STATE_RENDER_TARGET;
                    barrier.Transition.StateAfter =
                        D3D12_RESOURCE_STATE_COPY_SOURCE;
                    barrier.Transition.Subresource =
                        D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    copy_list->ResourceBarrier(1, &barrier);
                    D3D12_TEXTURE_COPY_LOCATION source{};
                    source.pResource = target;
                    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    D3D12_TEXTURE_COPY_LOCATION destination{};
                    destination.pResource = readback;
                    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    destination.PlacedFootprint.Footprint.Format =
                        DXGI_FORMAT_R8G8B8A8_UNORM;
                    destination.PlacedFootprint.Footprint.Width = 64;
                    destination.PlacedFootprint.Footprint.Height = 64;
                    destination.PlacedFootprint.Footprint.Depth = 1;
                    destination.PlacedFootprint.Footprint.RowPitch = 64 * 4;
                    copy_list->CopyTextureRegion(&destination, 0, 0, 0, &source,
                                                 nullptr);
                    copy_list->Close();
                    ID3D12CommandList* copy_lists[] = {copy_list};
                    queue->ExecuteCommandLists(1, copy_lists);
                    ID3D12Fence* copy_fence = nullptr;
                    device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                        IID_PPV_ARGS(&copy_fence));
                    HANDLE copy_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                    if (copy_fence != nullptr && copy_event != nullptr) {
                        queue->Signal(copy_fence, 2);
                        copy_fence->SetEventOnCompletion(2, copy_event);
                        WaitForSingleObject(copy_event, 5000);
                        void* mapped = nullptr;
                        if (SUCCEEDED(readback->Map(0, nullptr, &mapped))) {
                            const auto* bytes = static_cast<const unsigned char*>(mapped);
                            unsigned long long hash = 0xcbf29ce484222325ull;
                            for (size_t i = 0; i < 64 * 64 * 4; ++i) {
                                hash ^= bytes[i];
                                hash *= 0x100000001b3ull;
                            }
                            std::printf(
                                "d3d12 readback checksum=0x%016llX first=%u,%u,%u,%u center=%u,%u,%u,%u\n",
                                hash, bytes[0], bytes[1], bytes[2], bytes[3],
                                bytes[((64 / 2) * 64 + 64 / 2) * 4 + 0],
                                bytes[((64 / 2) * 64 + 64 / 2) * 4 + 1],
                                bytes[((64 / 2) * 64 + 64 / 2) * 4 + 2],
                                bytes[((64 / 2) * 64 + 64 / 2) * 4 + 3]);
                            if (FILE* dump = nullptr;
                                fopen_s(&dump, "vultra-d3d12-readback.bin", "wb") == 0 &&
                                dump != nullptr) {
                                fwrite(bytes, 1, 64 * 64 * 4, dump);
                                fclose(dump);
                            }
                            readback->Unmap(0, nullptr);
                        }
                        CloseHandle(copy_event);
                    }
                    if (copy_fence != nullptr) copy_fence->Release();
                    if (copy_list != nullptr) copy_list->Release();
                    if (copy_allocator != nullptr) copy_allocator->Release();
                    readback->Release();
                }
                command_list->Release();
            }
            if (rtv_heap != nullptr) rtv_heap->Release();
            if (target != nullptr) target->Release();
            if (pipeline != nullptr) pipeline->Release();
            if (vertex_buffer != nullptr) vertex_buffer->Release();
            if (constant_buffer != nullptr) constant_buffer->Release();
            if (descriptor_heap != nullptr) descriptor_heap->Release();
            if (texture_resource != nullptr) texture_resource->Release();
            if (uav_resource != nullptr) uav_resource->Release();
            if (root_signature != nullptr) root_signature->Release();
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
    // Swapchain presentation through the DXGI proxy when it is staged.
    if (queue != nullptr && window != nullptr) {
        IDXGISwapChain1* swapchain = nullptr;
        DXGI_SWAP_CHAIN_DESC1 swap_desc{};
        swap_desc.Width = 256;
        swap_desc.Height = 256;
        swap_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        swap_desc.SampleDesc.Count = 1;
        swap_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swap_desc.BufferCount = 2;
        swap_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        swap_desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
        IDXGIFactory2* factory2 = factory;
        factory2->AddRef();
        if (factory2 != nullptr) {
            const HRESULT swap_hr = factory2->CreateSwapChainForHwnd(
                queue, window, &swap_desc, nullptr, nullptr, &swapchain);
            std::printf("swapchain hr=0x%08X swapchain=%p\n",
                        static_cast<unsigned>(swap_hr),
                        static_cast<void*>(swapchain));
            if (swapchain != nullptr) {
                const HRESULT present_hr = swapchain->Present(0, 0);
                std::printf("present hr=0x%08X\n",
                            static_cast<unsigned>(present_hr));
                swapchain->Release();
            }
            factory2->Release();
        }
    }
    if (queue != nullptr) queue->Release();
    if (device != nullptr) device->Release();
    if (adapter != nullptr) adapter->Release();
    factory->Release();
    return exit_code;
}
