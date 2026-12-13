// Standalone D3D11 test application.
//
// This executable contains no Vultra code. It uses the normal D3D11/DXGI APIs;
// when launched with the staged proxy DLLs in its application directory, the
// loader substitutes them. It deliberately loads d3dcompiler_47.dll by name
// (not by an absolute System32 path) so an app-local compiler proxy is used
// for shader capture. It
// draws a deterministic fullscreen triangle and presents five frames.

#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

constexpr UINT kWidth = 256;
constexpr UINT kHeight = 256;
constexpr UINT kFrames = 5;
constexpr DWORD kWindowStyle = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;

const char* kHlsl = R"(
struct VSInput { float3 position : POSITION; };
struct VSOutput {
    float4 position : SV_POSITION;
    float4 color : COLOR0;
};
cbuffer ColorConstants : register(b0) { float4 color; };
VSOutput VSMain(VSInput input) {
    VSOutput output;
    output.position = float4(input.position, 1.0);
    output.color = color;
    return output;
}
float4 PSMain(VSOutput input) : SV_TARGET {
    return color;
}
)";

// Samples the four bound view types so the replay's descriptor writes for
// array, cube and 3D views are exercised, not just their uploads.
const char* kTextureViewsHlsl = R"(
struct VSInput { float3 position : POSITION; };
struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};
VSOutput VSMain(VSInput input) {
    VSOutput output;
    output.position = float4(input.position, 1.0);
    output.uv = input.position.xy * 0.5 + 0.5;
    return output;
}
Texture2D tex0 : register(t0);
Texture2DArray tex1 : register(t1);
TextureCube tex2 : register(t2);
Texture3D tex3 : register(t3);
SamplerState samp : register(s0);
float4 PSMain(VSOutput input) : SV_TARGET {
    float4 color = tex0.Sample(samp, input.uv);
    // Slice 1, and directions that cross cube faces in every quadrant.
    color += tex1.Sample(samp, float3(input.uv, 1.0));
    color += tex2.Sample(samp, float3(input.uv * 2.0 - 1.0, 1.0));
    color += tex3.Sample(samp, float3(input.uv, input.uv.x));
    return color;
}
)";

const char* kMrtHlsl = R"(
struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};
VSOutput VSMain(uint id : SV_VertexID) {
    float2 p = float2((id << 1) & 2, id & 2);
    VSOutput output;
    output.position = float4(p * 2.0 - 1.0, 0.0, 1.0);
    output.uv = p;
    return output;
}
struct PSOutput {
    float4 target0 : SV_Target0;
    float4 target1 : SV_Target1;
};
PSOutput PSMain(VSOutput input) {
    PSOutput output;
    // Pure 0/1 constants are exactly representable in UNORM8 on every vendor
    // while still proving that both render targets are written independently.
    output.target0 = float4(1.0, 0.0, 0.0, 1.0);
    output.target1 = float4(0.0, 0.0, 1.0, 1.0);
    return output;
}
)";

const char* kInstancedHlsl = R"(
struct VSOutput {
    float4 position : SV_POSITION;
    nointerpolation float3 color : COLOR0;
};
VSOutput VSMain(uint id : SV_VertexID, uint instance : SV_InstanceID) {
    static const float2 corners[6] = {
        float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0),
        float2(-1.0, 1.0), float2(1.0, -1.0), float2(1.0, 1.0)
    };
    float2 p = corners[id % 6];
    float x = p.x * 0.25 + (float(instance) - 1.0) * 0.55;
    VSOutput output;
    output.position = float4(x, p.y * 0.75, 0.0, 1.0);
    float3 colors[3] = {
        float3(1.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), float3(0.0, 0.0, 1.0)
    };
    output.color = colors[min(instance, 2)];
    return output;
}
float4 PSMain(VSOutput input) : SV_TARGET {
    return float4(input.color, 1.0);
}
)";

const char* kDeferredHlsl = R"(
cbuffer DeferredConstants : register(b0) { float4 tint; };
struct VSInput { float3 position : POSITION; float4 color : COLOR0; };
struct VSOutput {
    float4 position : SV_POSITION;
    float4 color : COLOR0;
};
VSOutput VSMain(VSInput input) {
    VSOutput output;
    output.position = float4(input.position, 1.0);
    output.color = input.color * tint;
    return output;
}
float4 PSMain(VSOutput input) : SV_TARGET {
    return input.color;
}
)";

const char* kMrtMultiHlsl = R"(
struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};
VSOutput VSMain(uint id : SV_VertexID) {
    float2 p = float2((id << 1) & 2, id & 2);
    VSOutput output;
    output.position = float4(p * 2.0 - 1.0, 0.0, 1.0);
    output.uv = p;
    return output;
}
struct PSOutput {
    float4 target0 : SV_Target0;
    float4 target1 : SV_Target1;
    float4 target2 : SV_Target2;
    float4 target3 : SV_Target3;
};
PSOutput PSMain(VSOutput input) {
    PSOutput output;
    output.target0 = float4(1.0, 0.0, 0.0, 1.0);
    output.target1 = float4(0.0, 0.0, 1.0, 1.0);
    output.target2 = float4(0.0, 1.0, 0.0, 1.0);
    output.target3 = float4(1.0, 1.0, 1.0, 1.0);
    return output;
}
)";

using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                      LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

struct WindowClass {
    HWND window = nullptr;
    std::wstring name;
    ~WindowClass() {
        if (window != nullptr) DestroyWindow(window);
        if (!name.empty()) UnregisterClassW(name.c_str(), GetModuleHandleW(nullptr));
    }
};

bool PumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) return false;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return true;
}

HWND CreateWindowForApp(WindowClass* guard, int window_x, int window_y) {
    guard->name = L"VultraStandaloneD3D11App";
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = guard->name.c_str();
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (RegisterClassW(&window_class) == 0) return nullptr;
    RECT rect{0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
    AdjustWindowRect(&rect, kWindowStyle, FALSE);
    guard->window = CreateWindowExW(0, guard->name.c_str(), L"Vultra standalone D3D11 app",
                                    kWindowStyle, window_x, window_y,
                                    rect.right - rect.left, rect.bottom - rect.top, nullptr,
                                    nullptr, window_class.hInstance, nullptr);
    if (guard->window == nullptr) {
        UnregisterClassW(guard->name.c_str(), window_class.hInstance);
        guard->name.clear();
        return nullptr;
    }
    ShowWindow(guard->window, SW_SHOWNA);
    UpdateWindow(guard->window);
    PumpMessages();
    return guard->window;
}

bool CompileSource(const D3DCompileFn compile, const char* source,
                   const char* source_name, const char* entry, const char* target,
                   ID3DBlob** blob) {
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(source, std::strlen(source), source_name, nullptr, nullptr,
                               entry, target,
                               D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                               blob, &errors);
    if (errors != nullptr) {
        if (FAILED(hr)) {
            std::fprintf(stderr, "%s\n", static_cast<const char*>(errors->GetBufferPointer()));
        }
        errors->Release();
    }
    return SUCCEEDED(hr) && blob != nullptr && *blob != nullptr;
}

bool Compile(const D3DCompileFn compile, const char* entry, const char* target, ID3DBlob** blob,
              const char* source = nullptr) {
    return CompileSource(compile, source != nullptr ? source : kHlsl, "standalone_app.hlsl",
                         entry, target, blob);
}

bool ReadFileBytes(const std::string& path, std::vector<uint8_t>* bytes) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    bytes->assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    return !bytes->empty();
}

bool WriteRawBackbuffer(ID3D11Device* device, ID3D11DeviceContext* context,
                        IDXGISwapChain1* swapchain, const std::string& path) {
    ID3D11Texture2D* backbuffer = nullptr;
    if (FAILED(swapchain->GetBuffer(0, IID_PPV_ARGS(&backbuffer))) || backbuffer == nullptr) {
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    backbuffer->GetDesc(&desc);
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        backbuffer->Release();
        return false;
    }
    D3D11_TEXTURE2D_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    bool ok = SUCCEEDED(device->CreateTexture2D(&staging_desc, nullptr, &staging)) &&
              staging != nullptr;
    if (ok) {
        context->CopyResource(staging, backbuffer);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const bool mapped_ok =
            SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped));
        ok = mapped_ok;
        if (mapped_ok && mapped.RowPitch < static_cast<UINT>(desc.Width) * 4) {
            ok = false;
        }
        if (ok) {
            std::ofstream output(path, std::ios::binary);
            ok = output.good();
            if (ok) {
                for (UINT slice = 0; slice < desc.ArraySize && ok; ++slice) {
                    const auto* slice_data = static_cast<const uint8_t*>(mapped.pData) +
                                             static_cast<size_t>(slice) * mapped.DepthPitch;
                    for (UINT y = 0; y < desc.Height; ++y) {
                        const auto* row = slice_data +
                                          static_cast<size_t>(y) * mapped.RowPitch;
                        output.write(reinterpret_cast<const char*>(row),
                                     static_cast<std::streamsize>(desc.Width) * 4);
                    }
                    ok = output.good();
                }
            }
        }
        if (mapped_ok) context->Unmap(staging, 0);
    }
    if (staging) staging->Release();
    backbuffer->Release();
    return ok;
}

bool WriteTextureBytes(ID3D11Device* device, ID3D11DeviceContext* context,
                       ID3D11Texture2D* texture, const std::string& path) {
    if (device == nullptr || context == nullptr || texture == nullptr) return false;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return false;
    D3D11_TEXTURE2D_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    bool ok = SUCCEEDED(device->CreateTexture2D(&staging_desc, nullptr, &staging)) &&
              staging != nullptr;
    if (ok) {
        context->CopyResource(staging, texture);
        std::ofstream output(path, std::ios::binary);
        ok = output.good();
        const auto level_extent = [](UINT base, UINT mip) {
            const UINT value = base >> mip;
            return value == 0 ? 1u : value;
        };
        for (UINT mip = 0; mip < desc.MipLevels && ok; ++mip) {
            D3D11_MAPPED_SUBRESOURCE level{};
            if (FAILED(context->Map(staging, mip, D3D11_MAP_READ, 0, &level))) {
                ok = false;
                break;
            }
            const UINT level_width = level_extent(desc.Width, mip);
            const UINT level_height = level_extent(desc.Height, mip);
            for (UINT slice = 0; slice < desc.ArraySize && ok; ++slice) {
                const auto* slice_data = static_cast<const uint8_t*>(level.pData) +
                                         static_cast<size_t>(slice) * level.DepthPitch;
                for (UINT y = 0; y < level_height; ++y) {
                    const auto* row = slice_data +
                                      static_cast<size_t>(y) * level.RowPitch;
                    output.write(reinterpret_cast<const char*>(row),
                                 static_cast<std::streamsize>(level_width) * 4);
                }
                ok = output.good();
            }
            context->Unmap(staging, mip);
        }
    }
    if (staging) staging->Release();
    return ok;
}
bool RunDeferredProbe(D3DCompileFn compile, ID3D11Device* device,
                      ID3D11DeviceContext* context, const std::string& output_dir) {
    constexpr UINT kProbeWidth = 64;
    constexpr UINT kProbeHeight = 64;
    wchar_t capture_directory[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"VULTRA_DRAW_FULL_DIR", capture_directory, MAX_PATH) == 0 ||
        capture_directory[0] == 0) {
        std::fprintf(stderr, "VULTRA_DRAW_FULL_DIR is required for --deferred\n");
        return false;
    }
    const std::wstring status_path =
        std::wstring(capture_directory) + L"\\deferred_status.txt";
    const std::wstring manifest_path = std::wstring(capture_directory) + L"\\manifest.txt";
    DeleteFileW(status_path.c_str());
    DeleteFileW(manifest_path.c_str());
    const std::string stage_path =
        output_dir.empty() ? std::string("deferred_stages.txt")
                           : output_dir + "\\deferred_stages.txt";
    if (!output_dir.empty()) CreateDirectoryA(output_dir.c_str(), nullptr);
    const auto stage = [&stage_path](const char* name) {
        std::ofstream output(stage_path, std::ios::app);
        output << name << "\n";
    };
    stage("start");

    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* input_layout = nullptr;
    ID3D11Buffer* vertex_buffer = nullptr;
    ID3D11Buffer* index_buffer = nullptr;
    ID3D11Buffer* constant_buffer = nullptr;
    ID3D11Texture2D* target = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Texture2D* source_texture = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* depth = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11DeviceContext* deferred_main = nullptr;
    ID3D11DeviceContext* deferred_decoy = nullptr;
    ID3D11CommandList* command_list = nullptr;
    ID3D11CommandList* decoy_list = nullptr;

    bool ok = CompileSource(compile, kDeferredHlsl, "deferred_probe.hlsl", "VSMain",
                            "vs_5_0", &vs_blob) &&
              CompileSource(compile, kDeferredHlsl, "deferred_probe.hlsl", "PSMain",
                            "ps_5_0", &ps_blob);
    if (ok) {
        ok = SUCCEEDED(device->CreateVertexShader(vs_blob->GetBufferPointer(),
                                                  vs_blob->GetBufferSize(), nullptr, &vs)) &&
             SUCCEEDED(device->CreatePixelShader(ps_blob->GetBufferPointer(),
                                                 ps_blob->GetBufferSize(), nullptr, &ps));
    }
    stage("shaders");
    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, sizeof(float) * 3,
         D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (ok) {
        ok = SUCCEEDED(device->CreateInputLayout(layout, 2, vs_blob->GetBufferPointer(),
                                                 vs_blob->GetBufferSize(), &input_layout));
    }
    const float vertices[] = {
        -0.75f, -0.75f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
        0.75f,  -0.75f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
        0.0f,   0.75f,  0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
    };
    const uint16_t indices[] = {0, 1, 2};
    const float tint[4] = {1.0f, 0.0f, 1.0f, 1.0f};
    D3D11_BUFFER_DESC buffer_desc{};
    buffer_desc.Usage = D3D11_USAGE_DEFAULT;
    buffer_desc.ByteWidth = sizeof(vertices);
    buffer_desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vertex_data{};
    vertex_data.pSysMem = vertices;
    if (ok) {
        ok = SUCCEEDED(device->CreateBuffer(&buffer_desc, &vertex_data, &vertex_buffer));
    }
    buffer_desc.ByteWidth = sizeof(indices);
    buffer_desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA index_data{};
    index_data.pSysMem = indices;
    if (ok) {
        ok = SUCCEEDED(device->CreateBuffer(&buffer_desc, &index_data, &index_buffer));
    }
    buffer_desc.ByteWidth = sizeof(tint);
    buffer_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA tint_data{};
    tint_data.pSysMem = tint;
    if (ok) {
        ok = SUCCEEDED(device->CreateBuffer(&buffer_desc, &tint_data, &constant_buffer));
    }
    stage("buffers");

    D3D11_TEXTURE2D_DESC target_desc{};
    target_desc.Width = kProbeWidth;
    target_desc.Height = kProbeHeight;
    target_desc.MipLevels = 1;
    target_desc.ArraySize = 1;
    target_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    target_desc.SampleDesc.Count = 1;
    target_desc.Usage = D3D11_USAGE_DEFAULT;
    target_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (ok) {
        ok = SUCCEEDED(device->CreateTexture2D(&target_desc, nullptr, &target)) &&
             SUCCEEDED(device->CreateRenderTargetView(target, nullptr, &rtv));
    }
    stage("target");
    D3D11_TEXTURE2D_DESC source_desc = target_desc;
    source_desc.Width = 4;
    source_desc.Height = 4;
    const float source_pixels[4 * 4 * 4] = {};
    D3D11_SUBRESOURCE_DATA source_data{};
    source_data.pSysMem = source_pixels;
    source_data.SysMemPitch = 4 * 4;
    if (ok) {
        ok = SUCCEEDED(device->CreateTexture2D(&source_desc, &source_data, &source_texture)) &&
             SUCCEEDED(device->CreateShaderResourceView(source_texture, nullptr, &srv));
    }
    D3D11_SAMPLER_DESC sampler_desc{};
    sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
    if (ok) ok = SUCCEEDED(device->CreateSamplerState(&sampler_desc, &sampler));
    stage("source");

    D3D11_BLEND_DESC blend_desc{};
    blend_desc.RenderTarget[0].BlendEnable = TRUE;
    blend_desc.RenderTarget[0].SrcBlend = D3D11_BLEND_BLEND_FACTOR;
    blend_desc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_BLEND_FACTOR;
    blend_desc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend_desc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend_desc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    blend_desc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend_desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    const float blend_factor[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    if (ok) ok = SUCCEEDED(device->CreateBlendState(&blend_desc, &blend));
    D3D11_DEPTH_STENCIL_DESC depth_desc{};
    depth_desc.DepthEnable = FALSE;
    depth_desc.StencilEnable = FALSE;
    if (ok) ok = SUCCEEDED(device->CreateDepthStencilState(&depth_desc, &depth));
    D3D11_RASTERIZER_DESC rasterizer_desc{};
    rasterizer_desc.FillMode = D3D11_FILL_SOLID;
    rasterizer_desc.CullMode = D3D11_CULL_NONE;
    rasterizer_desc.DepthClipEnable = TRUE;
    if (ok) ok = SUCCEEDED(device->CreateRasterizerState(&rasterizer_desc, &rasterizer));
    stage("states");

    if (ok) ok = SUCCEEDED(device->CreateDeferredContext(0, &deferred_main));
    if (ok) ok = SUCCEEDED(device->CreateDeferredContext(0, &deferred_decoy));
    stage("deferred-contexts");
    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kProbeWidth),
                                  static_cast<float>(kProbeHeight), 0.0f, 1.0f};
    const UINT stride = sizeof(float) * 7;
    const UINT vertex_offset = 0;
    if (ok) {
        stage("record-clear");
        deferred_main->ClearRenderTargetView(rtv, clear);
        stage("record-rtv");
        deferred_main->OMSetRenderTargets(1, &rtv, nullptr);
        stage("record-viewport");
        deferred_main->RSSetViewports(1, &viewport);
        deferred_main->RSSetState(rasterizer);
        stage("record-blend");
        deferred_main->OMSetBlendState(blend, blend_factor, 0xFFFFFFFFu);
        deferred_main->OMSetDepthStencilState(depth, 0);
        stage("record-input");
        deferred_main->IASetInputLayout(input_layout);
        deferred_main->IASetVertexBuffers(0, 1, &vertex_buffer, &stride, &vertex_offset);
        deferred_main->IASetIndexBuffer(index_buffer, DXGI_FORMAT_R16_UINT, 0);
        deferred_main->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        stage("record-vs-shader");
        deferred_main->VSSetShader(vs, nullptr, 0);
        stage("record-ps-shader");
        deferred_main->PSSetShader(ps, nullptr, 0);
        stage("record-vs-cb");
        deferred_main->VSSetConstantBuffers(0, 1, &constant_buffer);
        stage("record-ps-cb");
        deferred_main->PSSetConstantBuffers(0, 1, &constant_buffer);
        stage("record-ps-srv");
        deferred_main->PSSetShaderResources(0, 1, &srv);
        stage("record-ps-sampler");
        deferred_main->PSSetSamplers(0, 1, &sampler);
        stage("record-before-draw");
        deferred_main->DrawIndexed(3, 0, 0);
        stage("record-after-draw");
        ok = SUCCEEDED(deferred_main->FinishCommandList(FALSE, &command_list)) &&
             command_list != nullptr;
        stage("finish-main");
    }
    if (ok) {
        deferred_decoy->ClearRenderTargetView(rtv, clear);
        ok = SUCCEEDED(deferred_decoy->FinishCommandList(FALSE, &decoy_list)) &&
             decoy_list != nullptr;
        stage("finish-decoy");
    }
    if (ok) {
        // The capture must keep the recording context alive until the
        // command list is executed; releasing the app's reference early must
        // not lose or misassociate the capture.
        deferred_main->Release();
        deferred_main = nullptr;
        stage("release-recorder");
    }

    bool decoy_status_absent = false;
    bool capture_status_present = false;
    bool manifest_present = false;
    if (ok) {
        // Executing an unrelated command list first must not complete or write
        // the capture. Only the command list returned by FinishCommandList for
        // the recording context may finish it.
        context->ExecuteCommandList(decoy_list, FALSE);
        stage("execute-decoy");
        decoy_status_absent =
            GetFileAttributesW(status_path.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(manifest_path.c_str()) == INVALID_FILE_ATTRIBUTES;
        context->ExecuteCommandList(command_list, FALSE);
        stage("execute-main");
        capture_status_present =
            GetFileAttributesW(status_path.c_str()) != INVALID_FILE_ATTRIBUTES;
        manifest_present =
            GetFileAttributesW(manifest_path.c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    const bool target_written =
        output_dir.empty() ||
        WriteTextureBytes(device, context, target, output_dir + "\\deferred_target.bin");
    stage("target-readback");
    const bool passed = ok && decoy_status_absent && capture_status_present &&
                        manifest_present && target_written;
    if (!output_dir.empty()) {
        std::ofstream report(output_dir + "\\deferred_probe.txt");
        report << "deferred=" << (ok ? "ok" : "failed") << "\n"
               << "decoy_status_absent=" << (decoy_status_absent ? 1 : 0) << "\n"
               << "capture_status_present=" << (capture_status_present ? 1 : 0) << "\n"
               << "manifest_present=" << (manifest_present ? 1 : 0) << "\n"
               << "target_written=" << (target_written ? 1 : 0) << "\n"
               << "passed=" << (passed ? 1 : 0) << "\n";
    }
    stage("done");

    if (decoy_list) decoy_list->Release();
    if (command_list) command_list->Release();
    if (deferred_decoy) deferred_decoy->Release();
    if (deferred_main) deferred_main->Release();
    if (rasterizer) rasterizer->Release();
    if (depth) depth->Release();
    if (blend) blend->Release();
    if (sampler) sampler->Release();
    if (srv) srv->Release();
    if (source_texture) source_texture->Release();
    if (rtv) rtv->Release();
    if (target) target->Release();
    if (constant_buffer) constant_buffer->Release();
    if (index_buffer) index_buffer->Release();
    if (vertex_buffer) vertex_buffer->Release();
    if (input_layout) input_layout->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (ps_blob) ps_blob->Release();
    if (vs_blob) vs_blob->Release();
    return passed;
}

bool RunMrtProbe(D3DCompileFn compile, ID3D11Device* device,
                 ID3D11DeviceContext* context, const std::string& output_dir,
                 int target_count) {
    constexpr UINT kMrtWidth = 640;
    constexpr UINT kMrtHeight = 360;
    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11Texture2D* targets[4] = {};
    ID3D11RenderTargetView* rtvs[4] = {};
    if (target_count < 2 || target_count > 4) return false;

    const char* source = target_count == 2 ? kMrtHlsl : kMrtMultiHlsl;
    bool ok = CompileSource(compile, source, "mrt_probe.hlsl", "VSMain",
                            "vs_5_0", &vs_blob) &&
              CompileSource(compile, source, "mrt_probe.hlsl", "PSMain",
                            "ps_5_0", &ps_blob);
    if (ok) {
        ok = SUCCEEDED(device->CreateVertexShader(vs_blob->GetBufferPointer(),
                                                  vs_blob->GetBufferSize(), nullptr, &vs)) &&
             SUCCEEDED(device->CreatePixelShader(ps_blob->GetBufferPointer(),
                                                 ps_blob->GetBufferSize(), nullptr, &ps));
    }
    D3D11_TEXTURE2D_DESC target_desc{};
    target_desc.Width = kMrtWidth;
    target_desc.Height = kMrtHeight;
    target_desc.MipLevels = 1;
    target_desc.ArraySize = 1;
    target_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    target_desc.SampleDesc.Count = 1;
    target_desc.Usage = D3D11_USAGE_DEFAULT;
    target_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    for (UINT i = 0; ok && i < static_cast<UINT>(target_count); ++i) {
        ok = SUCCEEDED(device->CreateTexture2D(&target_desc, nullptr, &targets[i])) &&
             targets[i] != nullptr &&
             SUCCEEDED(device->CreateRenderTargetView(targets[i], nullptr, &rtvs[i])) &&
             rtvs[i] != nullptr;
    }
    D3D11_RASTERIZER_DESC rasterizer_desc{};
    rasterizer_desc.FillMode = D3D11_FILL_SOLID;
    rasterizer_desc.CullMode = D3D11_CULL_NONE;
    rasterizer_desc.DepthClipEnable = TRUE;
    if (ok) {
        ok = SUCCEEDED(device->CreateRasterizerState(&rasterizer_desc, &rasterizer));
    }
    if (ok) {
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        for (UINT i = 0; i < static_cast<UINT>(target_count); ++i) {
            context->ClearRenderTargetView(rtvs[i], clear);
        }
        D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kMrtWidth),
                                static_cast<float>(kMrtHeight), 0.0f, 1.0f};
        context->RSSetViewports(1, &viewport);
        context->RSSetState(rasterizer);
        context->OMSetRenderTargets(static_cast<UINT>(target_count), rtvs,
                                    nullptr);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        context->Draw(3, 0);
        if (!output_dir.empty()) {
            CreateDirectoryA(output_dir.c_str(), nullptr);
            for (UINT i = 0; ok && i < static_cast<UINT>(target_count); ++i) {
                ok = WriteTextureBytes(device, context, targets[i],
                                       output_dir + "\\mrt" +
                                           std::to_string(i) + ".bin");
            }
        }
    }
    for (UINT i = 0; i < 4; ++i) {
        if (rtvs[i]) rtvs[i]->Release();
        if (targets[i]) targets[i]->Release();
    }
    if (rasterizer) rasterizer->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (ps_blob) ps_blob->Release();
    if (vs_blob) vs_blob->Release();
    return ok;
}

bool RunInstancedProbe(D3DCompileFn compile, ID3D11Device* device,
                       ID3D11DeviceContext* context,
                       const std::string& output_dir, bool indexed,
                       bool indirect) {
    constexpr UINT kProbeWidth = 640;
    constexpr UINT kProbeHeight = 360;
    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11Texture2D* target = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Buffer* index_buffer = nullptr;
    ID3D11Buffer* indirect_buffer = nullptr;

    bool ok = CompileSource(compile, kInstancedHlsl, "instanced_probe.hlsl",
                            "VSMain", "vs_5_0", &vs_blob) &&
              CompileSource(compile, kInstancedHlsl, "instanced_probe.hlsl",
                            "PSMain", "ps_5_0", &ps_blob);
    if (ok) {
        ok = SUCCEEDED(device->CreateVertexShader(vs_blob->GetBufferPointer(),
                                                  vs_blob->GetBufferSize(),
                                                  nullptr, &vs)) &&
             SUCCEEDED(device->CreatePixelShader(ps_blob->GetBufferPointer(),
                                                 ps_blob->GetBufferSize(),
                                                 nullptr, &ps));
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = kProbeWidth;
    desc.Height = kProbeHeight;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (ok) {
        ok = SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &target)) &&
             target != nullptr &&
             SUCCEEDED(device->CreateRenderTargetView(target, nullptr, &rtv)) &&
             rtv != nullptr;
    }
    D3D11_RASTERIZER_DESC rasterizer_desc{};
    rasterizer_desc.FillMode = D3D11_FILL_SOLID;
    rasterizer_desc.CullMode = D3D11_CULL_NONE;
    rasterizer_desc.DepthClipEnable = TRUE;
    if (ok) {
        ok = SUCCEEDED(device->CreateRasterizerState(&rasterizer_desc,
                                                     &rasterizer));
    }
    if (ok) {
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        context->ClearRenderTargetView(rtv, clear);
        D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kProbeWidth),
                                static_cast<float>(kProbeHeight), 0.0f, 1.0f};
        context->RSSetViewports(1, &viewport);
        context->RSSetState(rasterizer);
        context->OMSetRenderTargets(1, &rtv, nullptr);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        if (indexed) {
            const uint16_t indices[6] = {0, 1, 2, 3, 4, 5};
            D3D11_BUFFER_DESC ib_desc{};
            ib_desc.ByteWidth = sizeof(indices);
            ib_desc.Usage = D3D11_USAGE_IMMUTABLE;
            ib_desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            D3D11_SUBRESOURCE_DATA ib_data{};
            ib_data.pSysMem = indices;
            if (FAILED(device->CreateBuffer(&ib_desc, &ib_data,
                                            &index_buffer)) ||
                index_buffer == nullptr) {
                ok = false;
            } else {
                context->IASetIndexBuffer(index_buffer, DXGI_FORMAT_R16_UINT,
                                          0);
                if (indirect) {
                    const UINT args[5] = {6, 3, 0, 0, 0};
                    D3D11_BUFFER_DESC args_desc{};
                    args_desc.ByteWidth = sizeof(args);
                    args_desc.Usage = D3D11_USAGE_DEFAULT;
                    args_desc.BindFlags = 0;
                    args_desc.MiscFlags =
                        D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
                    D3D11_SUBRESOURCE_DATA args_data{};
                    args_data.pSysMem = args;
                    if (FAILED(device->CreateBuffer(&args_desc, &args_data,
                                                    &indirect_buffer)) ||
                        indirect_buffer == nullptr) {
                        ok = false;
                    } else {
                        context->DrawIndexedInstancedIndirect(
                            indirect_buffer, 0);
                    }
                } else {
                    context->DrawIndexedInstanced(6, 3, 0, 0, 0);
                }
            }
        } else if (indirect) {
            const UINT args[4] = {6, 3, 0, 0};
            D3D11_BUFFER_DESC args_desc{};
            args_desc.ByteWidth = sizeof(args);
            args_desc.Usage = D3D11_USAGE_DEFAULT;
            args_desc.BindFlags = 0;
            args_desc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
            D3D11_SUBRESOURCE_DATA args_data{};
            args_data.pSysMem = args;
            if (FAILED(device->CreateBuffer(&args_desc, &args_data,
                                            &indirect_buffer)) ||
                indirect_buffer == nullptr) {
                ok = false;
            } else {
                context->DrawInstancedIndirect(indirect_buffer, 0);
            }
        } else {
            context->DrawInstanced(6, 3, 0, 0);
        }
        if (!output_dir.empty()) {
            CreateDirectoryA(output_dir.c_str(), nullptr);
            ok = WriteTextureBytes(device, context, target,
                                   output_dir + "\\instanced.bin");
        }
    }
    if (rtv) rtv->Release();
    if (index_buffer) index_buffer->Release();
    if (indirect_buffer) indirect_buffer->Release();
    if (target) target->Release();
    if (rasterizer) rasterizer->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (ps_blob) ps_blob->Release();
    if (vs_blob) vs_blob->Release();
    return ok;
}

} // namespace

// Binds one 2D, one 2D-array, one cube and one 3D SRV so the staged proxy's
// texture-slot capture sees every supported view dimension.
bool CreateTextureViewSrvs(ID3D11Device* device, ID3D11ShaderResourceView* srvs[8]) {
    const uint8_t texels[6 * 4 * 4 * 4] = {};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 4;
    desc.Height = 4;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = texels;
    data.SysMemPitch = 16;
    ID3D11Texture2D* texture = nullptr;
    bool ok = SUCCEEDED(device->CreateTexture2D(&desc, &data, &texture)) &&
              SUCCEEDED(device->CreateShaderResourceView(texture, nullptr, &srvs[0]));
    if (texture != nullptr) texture->Release();
    texture = nullptr;
    // Distinct slice contents make the replay sensitive to the array, cube
    // and 3D coordinate conventions.
    const auto fill_slice = [](std::vector<uint8_t>* bytes, uint8_t r, uint8_t g,
                               uint8_t b) {
        bytes->assign(4 * 4 * 4, 0);
        for (size_t pixel = 0; pixel < 16; ++pixel) {
            (*bytes)[pixel * 4 + 0] = r;
            (*bytes)[pixel * 4 + 1] = g;
            (*bytes)[pixel * 4 + 2] = b;
            (*bytes)[pixel * 4 + 3] = 0xFF;
        }
    };
    // 2D array, two slices.
    desc.ArraySize = 2;
    std::vector<std::vector<uint8_t>> array_slices(2);
    D3D11_SUBRESOURCE_DATA array_data[2] = {};
    for (size_t slice = 0; slice < array_slices.size(); ++slice) {
        fill_slice(&array_slices[slice], static_cast<uint8_t>(0x20 + slice * 0x60),
                   0x40, static_cast<uint8_t>(0xE0 - slice * 0x60));
        array_data[slice] = {array_slices[slice].data(), 16, 0};
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv_desc.Format = desc.Format;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    srv_desc.Texture2DArray.ArraySize = 2;
    srv_desc.Texture2DArray.MipLevels = 1;
    ok = ok && SUCCEEDED(device->CreateTexture2D(&desc, array_data, &texture)) &&
         SUCCEEDED(device->CreateShaderResourceView(texture, &srv_desc, &srvs[1]));
    if (texture != nullptr) texture->Release();
    texture = nullptr;
    // Cube, six faces with distinct colors.
    desc.ArraySize = 6;
    desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    std::vector<std::vector<uint8_t>> cube_faces(6);
    D3D11_SUBRESOURCE_DATA cube_data[6] = {};
    for (size_t face = 0; face < cube_faces.size(); ++face) {
        fill_slice(&cube_faces[face],
                   static_cast<uint8_t>(0x18 + face * 0x28),
                   static_cast<uint8_t>(0xF8 - face * 0x28),
                   static_cast<uint8_t>(face * 0x18));
        cube_data[face] = {cube_faces[face].data(), 16, 0};
    }
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
    srv_desc.TextureCube.MipLevels = 1;
    ok = ok && SUCCEEDED(device->CreateTexture2D(&desc, cube_data, &texture)) &&
         SUCCEEDED(device->CreateShaderResourceView(texture, &srv_desc, &srvs[2]));
    if (texture != nullptr) texture->Release();
    // 3D, two depth slices with distinct colors.
    D3D11_TEXTURE3D_DESC desc3d{};
    desc3d.Width = 4;
    desc3d.Height = 4;
    desc3d.Depth = 2;
    desc3d.MipLevels = 1;
    desc3d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc3d.Usage = D3D11_USAGE_DEFAULT;
    desc3d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint8_t> volume;
    {
        std::vector<uint8_t> front;
        std::vector<uint8_t> back;
        fill_slice(&front, 0xC0, 0x30, 0x30);
        fill_slice(&back, 0x30, 0xC0, 0x30);
        volume = front;
        volume.insert(volume.end(), back.begin(), back.end());
    }
    const D3D11_SUBRESOURCE_DATA volume_data{volume.data(), 16, 64};
    ID3D11Texture3D* texture3d = nullptr;
    ok = ok && SUCCEEDED(device->CreateTexture3D(&desc3d, &volume_data, &texture3d)) &&
         SUCCEEDED(device->CreateShaderResourceView(texture3d, nullptr, &srvs[3]));
    if (texture3d != nullptr) texture3d->Release();
    // A cube beyond slot 3 proves the capture covers registers above t3; the
    // two slots before it stay empty and become placeholders.
    desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
    srv_desc.TextureCube.MipLevels = 1;
    texture = nullptr;
    ok = ok && SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture)) &&
         SUCCEEDED(device->CreateShaderResourceView(texture, &srv_desc, &srvs[6]));
    if (texture != nullptr) texture->Release();
    if (!ok) {
        for (int i = 0; i < 8; ++i) {
            if (srvs[i] != nullptr) {
                srvs[i]->Release();
                srvs[i] = nullptr;
            }
        }
    }
    return ok;
}

int main(int argc, char** argv) {
    int window_x = CW_USEDEFAULT;
    int window_y = CW_USEDEFAULT;
    std::string dxbc_vs_path;
    std::string dxbc_ps_path;
    std::string raw_output_path;
    bool mrt_mode = false;
    int mrt_target_count = 2;
    std::string mrt_output_dir;
    bool instanced_mode = false;
    bool instanced_indexed = false;
    bool instanced_indirect = false;
    std::string instanced_output_dir;
    bool deferred_mode = false;
    std::string deferred_output_dir;
    bool texture_views_mode = false;
    int adapter_index = -1;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--mrt") == 0) {
            mrt_mode = true;
        } else if (std::strcmp(argv[i], "--mrt-extra-target") == 0) {
            mrt_target_count = 3;
        } else if (std::strcmp(argv[i], "--mrt-count") == 0 &&
                   i + 1 < argc) {
            const int count = std::atoi(argv[++i]);
            if (count < 2 || count > 4) {
                std::fprintf(stderr, "--mrt-count must be 2, 3 or 4\n");
                return 2;
            }
            mrt_target_count = count;
        } else if (std::strcmp(argv[i], "--mrt-output-dir") == 0 &&
                   i + 1 < argc) {
            mrt_output_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--instanced") == 0) {
            instanced_mode = true;
        } else if (std::strcmp(argv[i], "--instanced-indexed") == 0) {
            instanced_mode = true;
            instanced_indexed = true;
        } else if (std::strcmp(argv[i], "--instanced-indirect") == 0) {
            instanced_mode = true;
            instanced_indexed = true;
            instanced_indirect = true;
        } else if (std::strcmp(argv[i], "--instanced-indirect-vertices") == 0) {
            instanced_mode = true;
            instanced_indexed = false;
            instanced_indirect = true;
        } else if (std::strcmp(argv[i], "--instanced-output-dir") == 0 &&
                   i + 1 < argc) {
            instanced_output_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--deferred") == 0) {
            deferred_mode = true;
        } else if (std::strcmp(argv[i], "--deferred-output-dir") == 0 &&
                   i + 1 < argc) {
            deferred_output_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--texture-views") == 0) {
            texture_views_mode = true;
        } else if (std::strcmp(argv[i], "--adapter-index") == 0 && i + 1 < argc) {
            adapter_index = std::atoi(argv[++i]);
        }
    }
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--window-x") == 0) {
            window_x = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--window-y") == 0) {
            window_y = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--dxbc-vs") == 0) {
            dxbc_vs_path = argv[++i];
        } else if (std::strcmp(argv[i], "--dxbc-ps") == 0) {
            dxbc_ps_path = argv[++i];
        } else if (std::strcmp(argv[i], "--raw-output") == 0) {
            raw_output_path = argv[++i];
        }
    }

    WindowClass window_guard;
    HWND window = CreateWindowForApp(&window_guard, window_x, window_y);
    if (window == nullptr) {
        std::fprintf(stderr, "window creation failed\n");
        return 1;
    }

    // Load by name so an app-local staged d3dcompiler proxy is used when
    // present; fall back to System32 for the direct run.
    HMODULE compiler_module = LoadLibraryW(L"d3dcompiler_47.dll");
    if (compiler_module == nullptr) {
        wchar_t system_directory[MAX_PATH] = {};
        if (GetSystemDirectoryW(system_directory, MAX_PATH) != 0) {
            std::wstring compiler_path = system_directory;
            compiler_path += L"\\d3dcompiler_47.dll";
            compiler_module = LoadLibraryExW(compiler_path.c_str(), nullptr,
                                             LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
    }
    const auto compile = compiler_module != nullptr
                             ? reinterpret_cast<D3DCompileFn>(
                                   GetProcAddress(compiler_module, "D3DCompile"))
                             : nullptr;
    if (compile == nullptr) {
        std::fprintf(stderr, "D3DCompile not available\n");
        if (compiler_module) FreeLibrary(compiler_module);
        return 1;
    }

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    IDXGIAdapter1* chosen_adapter = nullptr;
    if (adapter_index >= 0) {
        IDXGIFactory1* adapter_factory = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&adapter_factory))) &&
            adapter_factory != nullptr) {
            IDXGIAdapter1* candidate = nullptr;
            if (adapter_factory->EnumAdapters1(static_cast<UINT>(adapter_index),
                                               &candidate) == S_OK &&
                candidate != nullptr) {
                DXGI_ADAPTER_DESC1 adapter_desc{};
                candidate->GetDesc1(&adapter_desc);
                std::printf("adapter_index=%d name=%ls\n", adapter_index,
                            adapter_desc.Description);
                chosen_adapter = candidate;
            }
            adapter_factory->Release();
        }
    }
    // A caller-supplied adapter requires D3D_DRIVER_TYPE_UNKNOWN.
    const D3D_DRIVER_TYPE driver_type =
        chosen_adapter != nullptr ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE;
    HRESULT hr = D3D11CreateDevice(chosen_adapter, driver_type, nullptr, 0, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device,
                                   &level, &context);
    if (chosen_adapter != nullptr) chosen_adapter->Release();
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device,
                               &level, &context);
    }
    if (FAILED(hr) || device == nullptr || context == nullptr) {
        std::fprintf(stderr, "D3D11CreateDevice failed (0x%08X)\n", static_cast<unsigned>(hr));
        FreeLibrary(compiler_module);
        return 1;
    }
    {
        IDXGIDevice* dxgi_device = nullptr;
        if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device))) &&
            dxgi_device != nullptr) {
            IDXGIAdapter* adapter = nullptr;
            if (SUCCEEDED(dxgi_device->GetAdapter(&adapter)) && adapter != nullptr) {
                DXGI_ADAPTER_DESC adapter_desc{};
                if (SUCCEEDED(adapter->GetDesc(&adapter_desc))) {
                    char adapter_name[512] = {};
                    WideCharToMultiByte(CP_UTF8, 0, adapter_desc.Description, -1, adapter_name,
                                        sizeof(adapter_name), nullptr, nullptr);
                    std::printf("adapter=%s\nfeature=0x%04X\n", adapter_name,
                                static_cast<unsigned>(level));
                }
                adapter->Release();
            }
            dxgi_device->Release();
        }
    }

    IDXGIFactory2* factory = nullptr;
    hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || factory == nullptr) {
        std::fprintf(stderr, "CreateDXGIFactory1 failed (0x%08X)\n", static_cast<unsigned>(hr));
        context->Release();
        device->Release();
        FreeLibrary(compiler_module);
        return 1;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;

    IDXGISwapChain1* swapchain = nullptr;
    hr = factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &swapchain);
    if (FAILED(hr) || swapchain == nullptr) {
        std::fprintf(stderr, "CreateSwapChainForHwnd failed (0x%08X)\n", static_cast<unsigned>(hr));
        factory->Release();
        context->Release();
        device->Release();
        FreeLibrary(compiler_module);
        return 1;
    }

    if (instanced_mode) {
        const bool ok = RunInstancedProbe(compile, device, context,
                                          instanced_output_dir,
                                          instanced_indexed,
                                          instanced_indirect);
        swapchain->Release();
        factory->Release();
        context->Release();
        device->Release();
        FreeLibrary(compiler_module);
        return ok ? 0 : 1;
    }
    if (mrt_mode) {
        const bool ok = RunMrtProbe(compile, device, context, mrt_output_dir,
                                    mrt_target_count);
        swapchain->Release();
        factory->Release();
        context->Release();
        device->Release();
        FreeLibrary(compiler_module);
        return ok ? 0 : 1;
    }
    if (deferred_mode) {
        const bool ok = RunDeferredProbe(compile, device, context, deferred_output_dir);
        swapchain->Release();
        factory->Release();
        context->Release();
        device->Release();
        FreeLibrary(compiler_module);
        return ok ? 0 : 1;
    }

    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    std::vector<uint8_t> vs_bytecode;
    std::vector<uint8_t> ps_bytecode;
    if (!dxbc_vs_path.empty()) {
        if (!ReadFileBytes(dxbc_vs_path, &vs_bytecode)) {
            std::fprintf(stderr, "could not read DXBC vertex shader: %s\n",
                         dxbc_vs_path.c_str());
            swapchain->Release();
            factory->Release();
            context->Release();
            device->Release();
            FreeLibrary(compiler_module);
            return 1;
        }
    } else if (!Compile(compile, "VSMain", "vs_5_0", &vs_blob,
                        texture_views_mode ? kTextureViewsHlsl : nullptr)) {
        if (vs_blob) vs_blob->Release();
        swapchain->Release();
        factory->Release();
        context->Release();
        device->Release();
        FreeLibrary(compiler_module);
        return 1;
    }
    if (!dxbc_ps_path.empty()) {
        if (!ReadFileBytes(dxbc_ps_path, &ps_bytecode)) {
            std::fprintf(stderr, "could not read DXBC pixel shader: %s\n",
                         dxbc_ps_path.c_str());
            if (vs_blob) vs_blob->Release();
            swapchain->Release();
            factory->Release();
            context->Release();
            device->Release();
            FreeLibrary(compiler_module);
            return 1;
        }
    } else if (!Compile(compile, "PSMain", "ps_5_0", &ps_blob,
                        texture_views_mode ? kTextureViewsHlsl : nullptr)) {
        if (ps_blob) ps_blob->Release();
        if (vs_blob) vs_blob->Release();
        swapchain->Release();
        factory->Release();
        context->Release();
        device->Release();
        FreeLibrary(compiler_module);
        return 1;
    }

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* input_layout = nullptr;
    ID3D11Buffer* vertex_buffer = nullptr;
    ID3D11Buffer* constant_buffer = nullptr;
    ID3D11Buffer* constant_buffer_b1 = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11Texture2D* backbuffer = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    const bool game_vertex_shader = !vs_bytecode.empty();

    if (!game_vertex_shader) {
        hr = device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(),
                                        nullptr, &vs);
    } else {
        hr = device->CreateVertexShader(vs_bytecode.data(), vs_bytecode.size(), nullptr, &vs);
    }
    if (SUCCEEDED(hr)) {
        if (!ps_bytecode.empty()) {
            hr = device->CreatePixelShader(ps_bytecode.data(), ps_bytecode.size(), nullptr, &ps);
        } else {
            hr = device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(),
                                           nullptr, &ps);
        }
    }
    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, sizeof(float) * 3,
         D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    const void* vs_bytecode_data =
        game_vertex_shader ? static_cast<const void*>(vs_bytecode.data())
                           : vs_blob->GetBufferPointer();
    const SIZE_T vs_bytecode_size =
        game_vertex_shader ? vs_bytecode.size() : vs_blob->GetBufferSize();
    if (SUCCEEDED(hr)) {
        hr = device->CreateInputLayout(layout, game_vertex_shader ? 2 : 1, vs_bytecode_data,
                                       vs_bytecode_size, &input_layout);
    }

    const float synthetic_color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    const float game_shader_color[4] = {0.1f, 0.2f, 0.3f, 1.0f};
    const float* color =
        (!dxbc_vs_path.empty() || !dxbc_ps_path.empty()) ? game_shader_color : synthetic_color;
    std::vector<float> vertices = {-1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f,
                                   -1.0f, 3.0f, 0.0f};
    if (game_vertex_shader) {
        vertices.clear();
        const float positions[3][3] = {{-1.0f, -1.0f, 0.0f},
                                       {3.0f, -1.0f, 0.0f},
                                       {-1.0f, 3.0f, 0.0f}};
        for (const auto& position : positions) {
            vertices.push_back(position[0]);
            vertices.push_back(position[1]);
            vertices.push_back(position[2]);
            vertices.push_back(color[0]);
            vertices.push_back(color[1]);
            vertices.push_back(color[2]);
            vertices.push_back(color[3]);
        }
    }
    D3D11_BUFFER_DESC buffer_desc{};
    buffer_desc.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(float));
    buffer_desc.Usage = D3D11_USAGE_DEFAULT;
    buffer_desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vertex_data{};
    vertex_data.pSysMem = vertices.data();
    if (SUCCEEDED(hr)) {
        hr = device->CreateBuffer(&buffer_desc, &vertex_data, &vertex_buffer);
    }

    if (game_vertex_shader) {
        float cb0[16] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                         0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        float cb1[21 * 4] = {};
        cb1[17 * 4 + 0] = 1.0f;
        cb1[18 * 4 + 1] = 1.0f;
        cb1[19 * 4 + 2] = 1.0f;
        cb1[20 * 4 + 3] = 1.0f;
        buffer_desc.ByteWidth = sizeof(cb0);
        buffer_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA cb0_data{};
        cb0_data.pSysMem = cb0;
        if (SUCCEEDED(hr)) {
            hr = device->CreateBuffer(&buffer_desc, &cb0_data, &constant_buffer);
        }
        buffer_desc.ByteWidth = sizeof(cb1);
        D3D11_SUBRESOURCE_DATA cb1_data{};
        cb1_data.pSysMem = cb1;
        if (SUCCEEDED(hr)) {
            hr = device->CreateBuffer(&buffer_desc, &cb1_data, &constant_buffer_b1);
        }
    } else {
        buffer_desc.ByteWidth = sizeof(game_shader_color);
        buffer_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA color_data{};
        color_data.pSysMem = color;
        if (SUCCEEDED(hr)) {
            hr = device->CreateBuffer(&buffer_desc, &color_data, &constant_buffer);
        }
    }

    D3D11_RASTERIZER_DESC rasterizer_desc{};
    rasterizer_desc.FillMode = D3D11_FILL_SOLID;
    rasterizer_desc.CullMode = D3D11_CULL_NONE;
    rasterizer_desc.DepthClipEnable = TRUE;
    if (SUCCEEDED(hr)) {
        hr = device->CreateRasterizerState(&rasterizer_desc, &rasterizer);
    }
    if (SUCCEEDED(hr)) {
        hr = swapchain->GetBuffer(0, IID_PPV_ARGS(&backbuffer));
    }
    if (SUCCEEDED(hr)) {
        hr = device->CreateRenderTargetView(backbuffer, nullptr, &rtv);
    }
    if (FAILED(hr) || rtv == nullptr) {
        std::fprintf(stderr, "pipeline creation failed (0x%08X)\n", static_cast<unsigned>(hr));
        if (rtv) rtv->Release();
        if (backbuffer) backbuffer->Release();
        if (rasterizer) rasterizer->Release();
        if (constant_buffer_b1) constant_buffer_b1->Release();
        if (constant_buffer) constant_buffer->Release();
        if (vertex_buffer) vertex_buffer->Release();
        if (input_layout) input_layout->Release();
        if (ps) ps->Release();
        if (vs) vs->Release();
        if (ps_blob) ps_blob->Release();
        if (vs_blob) vs_blob->Release();
        swapchain->Release();
        factory->Release();
        context->Release();
        device->Release();
        FreeLibrary(compiler_module);
        return 1;
    }

    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight),
                            0.0f, 1.0f};
    int exit_code = 0;
    ID3D11ShaderResourceView* view_srvs[8] = {};
    ID3D11SamplerState* view_sampler = nullptr;
    if (texture_views_mode && !CreateTextureViewSrvs(device, view_srvs)) {
        std::fprintf(stderr, "texture view creation failed\n");
        exit_code = 1;
    }
    ID3D11Texture2D* array_target = nullptr;
    ID3D11RenderTargetView* array_rtv = nullptr;
    if (texture_views_mode && exit_code == 0) {
        D3D11_TEXTURE2D_DESC array_desc{};
        array_desc.Width = kWidth;
        array_desc.Height = kHeight;
        array_desc.MipLevels = 1;
        array_desc.ArraySize = 2;
        array_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        array_desc.SampleDesc.Count = 1;
        array_desc.Usage = D3D11_USAGE_DEFAULT;
        array_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&array_desc, nullptr, &array_target))) {
            exit_code = 1;
        }
        if (exit_code == 0) {
            // Slice 1 of a 2D array: the replay treats it as a plain 2D target.
            D3D11_RENDER_TARGET_VIEW_DESC view_desc{};
            view_desc.Format = array_desc.Format;
            view_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            view_desc.Texture2DArray.FirstArraySlice = 0;
            view_desc.Texture2DArray.ArraySize = 2;
            if (FAILED(device->CreateRenderTargetView(array_target, &view_desc,
                                                     &array_rtv))) {
                exit_code = 1;
            }
        }
    }
    ID3D11Texture2D* msaa_target = nullptr;
    ID3D11RenderTargetView* msaa_rtv = nullptr;
    if (texture_views_mode && exit_code == 0) {
        D3D11_TEXTURE2D_DESC msaa_desc{};
        msaa_desc.Width = kWidth;
        msaa_desc.Height = kHeight;
        msaa_desc.MipLevels = 1;
        msaa_desc.ArraySize = 1;
        msaa_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        msaa_desc.SampleDesc.Count = 4;
        msaa_desc.Usage = D3D11_USAGE_DEFAULT;
        msaa_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&msaa_desc, nullptr, &msaa_target)) ||
            FAILED(device->CreateRenderTargetView(msaa_target, nullptr, &msaa_rtv))) {
            exit_code = 1;
        }
    }
    if (texture_views_mode && exit_code == 0) {
        D3D11_SAMPLER_DESC sampler_desc{};
        sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sampler_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&sampler_desc, &view_sampler))) {
            std::fprintf(stderr, "texture view sampler creation failed\n");
            exit_code = 1;
        }
    }
    for (UINT frame = 0; frame < kFrames && exit_code == 0; ++frame) {
        // Frame 0 renders into the array slice, frame 1 into the MSAA target.
        ID3D11RenderTargetView* frame_target =
            (frame == 0 && array_rtv != nullptr)
                ? array_rtv
                : (frame == 1 && msaa_rtv != nullptr ? msaa_rtv : rtv);
        context->ClearRenderTargetView(frame_target, clear);
        context->RSSetViewports(1, &viewport);
        context->RSSetState(rasterizer);
        context->OMSetRenderTargets(1, &frame_target, nullptr);
        const UINT stride = game_vertex_shader ? sizeof(float) * 7 : sizeof(float) * 3;
        const UINT offset = 0;
        context->IASetInputLayout(input_layout);
        context->IASetVertexBuffers(0, 1, &vertex_buffer, &stride, &offset);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs, nullptr, 0);
        context->VSSetConstantBuffers(0, 1, &constant_buffer);
        if (constant_buffer_b1) context->VSSetConstantBuffers(1, 1, &constant_buffer_b1);
        context->PSSetConstantBuffers(0, 1, &constant_buffer);
        context->PSSetShader(ps, nullptr, 0);
        if (view_srvs[0] != nullptr) context->PSSetShaderResources(0, 8, view_srvs);
        if (view_sampler != nullptr) context->PSSetSamplers(0, 1, &view_sampler);
        context->Draw(3, 0);
        if (!raw_output_path.empty() && frame == 0) {
            if (!WriteRawBackbuffer(device, context, swapchain, raw_output_path)) {
                std::fprintf(stderr, "could not write raw backbuffer: %s\n",
                             raw_output_path.c_str());
                exit_code = 1;
                break;
            }
        }
        DXGI_PRESENT_PARAMETERS parameters{};
        const HRESULT present = swapchain->Present1(0, 0, &parameters);
        if (present != S_OK) {
            std::fprintf(stderr, "Present1 failed (0x%08X)\n", static_cast<unsigned>(present));
            exit_code = 1;
            break;
        }
        PumpMessages();
        Sleep(10);
    }

    for (int i = 0; i < 8; ++i) {
        if (view_srvs[i] != nullptr) view_srvs[i]->Release();
    }
    if (view_sampler != nullptr) view_sampler->Release();
    if (msaa_rtv != nullptr) msaa_rtv->Release();
    if (msaa_target != nullptr) msaa_target->Release();
    if (array_rtv != nullptr) array_rtv->Release();
    if (array_target != nullptr) array_target->Release();
    if (rtv) rtv->Release();
    if (backbuffer) backbuffer->Release();
    if (rasterizer) rasterizer->Release();
    if (constant_buffer_b1) constant_buffer_b1->Release();
    if (constant_buffer) constant_buffer->Release();
    if (vertex_buffer) vertex_buffer->Release();
    if (input_layout) input_layout->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (ps_blob) ps_blob->Release();
    if (vs_blob) vs_blob->Release();
    swapchain->Release();
    factory->Release();
    context->Release();
    device->Release();
    FreeLibrary(compiler_module);
    return exit_code;
}
