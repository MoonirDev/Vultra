// Minimal D3D9 test app for the staged proxy.
//
// Creates a windowed D3D9 device, compiles a vs_2_0/ps_2_0 pair, draws one
// indexed triangle and presents. Used with vultra_d3d9_proxy.dll staged as
// d3d9.dll to validate interception and capture.

#include <windows.h>

#include <d3d9.h>
#include <d3dcompiler.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace {

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam,
                           LPARAM lparam) {
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

HWND CreateHiddenWindow(HINSTANCE instance) {
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = WindowProc;
    window_class.hInstance = instance;
    window_class.lpszClassName = L"VultraD3d9App";
    RegisterClassW(&window_class);
    return CreateWindowExW(0, window_class.lpszClassName, L"Vultra D3D9",
                           WS_OVERLAPPEDWINDOW, 0, 0, 128, 128, nullptr,
                           nullptr, instance, nullptr);
}

} // namespace

int main() {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const HWND window = CreateHiddenWindow(instance);
    if (window == nullptr) return 1;

    IDirect3D9* d3d9 = Direct3DCreate9(D3D_SDK_VERSION);
    if (d3d9 == nullptr) {
        std::printf("Direct3DCreate9 failed\n");
        return 1;
    }
    D3DPRESENT_PARAMETERS present{};
    present.Windowed = TRUE;
    present.hDeviceWindow = window;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    present.BackBufferWidth = 64;
    present.BackBufferHeight = 64;
    present.BackBufferFormat = D3DFMT_A8R8G8B8;
    present.BackBufferCount = 1;
    IDirect3DDevice9* device = nullptr;
    HRESULT hr = d3d9->CreateDevice(
        D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
        D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &present,
        &device);
    if (FAILED(hr)) {
        hr = d3d9->CreateDevice(
            D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
            &present, &device);
    }
    if (FAILED(hr) || device == nullptr) {
        std::printf("CreateDevice failed 0x%08lx\n", static_cast<unsigned long>(hr));
        d3d9->Release();
        return 1;
    }

    const char* vs_source =
        "struct VSOut { float4 pos : POSITION; float4 color : COLOR0; "
        "float2 uv : TEXCOORD0; };\n"
        "VSOut main(float3 position : POSITION, float2 uv : TEXCOORD0) {\n"
        "  VSOut output;\n"
        "  output.pos = float4(position, 1.0);\n"
        "  output.color = float4(0.1, 0.9, 0.2, 1.0);\n"
        "  output.uv = uv;\n"
        "  return output;\n"
        "}\n";
    const char* ps_source =
        "sampler2D tex0 : register(s0);\n"
        "float4 main(float4 color : COLOR0, float2 uv : TEXCOORD0) : COLOR {\n"
        "  return tex2D(tex0, uv) * color;\n"
        "}\n";
    ID3DBlob* vs_blob = nullptr;
    ID3DBlob* ps_blob = nullptr;
    if (FAILED(D3DCompile(vs_source, std::strlen(vs_source), "d3d9.hlsl", nullptr,
                         nullptr, "main", "vs_2_0", 0, 0, &vs_blob, nullptr)) ||
        FAILED(D3DCompile(ps_source, std::strlen(ps_source), "d3d9.hlsl", nullptr,
                          nullptr, "main", "ps_2_0", 0, 0, &ps_blob, nullptr))) {
        std::printf("shader compilation failed\n");
        device->Release();
        d3d9->Release();
        return 1;
    }
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    device->CreateVertexShader(
        static_cast<const DWORD*>(vs_blob->GetBufferPointer()), &vs);
    device->CreatePixelShader(
        static_cast<const DWORD*>(ps_blob->GetBufferPointer()), &ps);
    vs_blob->Release();
    ps_blob->Release();

    D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9* declaration = nullptr;
    device->CreateVertexDeclaration(elements, &declaration);
    IDirect3DVertexBuffer9* vertex_buffer = nullptr;
    device->CreateVertexBuffer(60, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED,
                               &vertex_buffer, nullptr);
    // Interleaved position (float3) and texture coordinate (float2).
    const float vertices[3][5] = {{-0.5f, -0.5f, 0.0f, 0.0f, 0.0f},
                                 {0.0f, 0.5f, 0.0f, 0.5f, 1.0f},
                                 {0.5f, -0.5f, 0.0f, 1.0f, 0.0f}};
    void* locked = nullptr;
    if (vertex_buffer != nullptr &&
        SUCCEEDED(vertex_buffer->Lock(0, sizeof(vertices), &locked, 0))) {
        std::memcpy(locked, vertices, sizeof(vertices));
        vertex_buffer->Unlock();
    }
    IDirect3DIndexBuffer9* index_buffer = nullptr;
    device->CreateIndexBuffer(6, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16,
                              D3DPOOL_MANAGED, &index_buffer, nullptr);
    const uint16_t indices[3] = {0, 1, 2};
    if (index_buffer != nullptr &&
        SUCCEEDED(index_buffer->Lock(0, sizeof(indices), &locked, 0))) {
        std::memcpy(locked, indices, sizeof(indices));
        index_buffer->Unlock();
    }

    // A known 4x4 texture and a vertex constant so the proxy capture contains
    // real data instead of placeholders.
    IDirect3DTexture9* test_texture = nullptr;
    if (SUCCEEDED(device->CreateTexture(2, 2, 2, 0, D3DFMT_A8R8G8B8,
                                       D3DPOOL_MANAGED, &test_texture, nullptr)) &&
        test_texture != nullptr) {
        // Distinct texels: (0,0) red, (1,0) green, (0,1) blue, (1,1) yellow.
        const uint8_t texels[2][2][4] = {
            {{0, 0, 255, 255}, {0, 255, 0, 255}},
            {{255, 0, 0, 255}, {0, 255, 255, 255}}};
        D3DLOCKED_RECT locked_rect{};
        if (SUCCEEDED(test_texture->LockRect(0, &locked_rect, nullptr, 0))) {
            for (uint32_t y = 0; y < 2; ++y) {
                auto* row = static_cast<uint8_t*>(locked_rect.pBits) +
                            static_cast<size_t>(y) * locked_rect.Pitch;
                for (uint32_t x = 0; x < 2; ++x) {
                    std::memcpy(row + x * 4, texels[y][x], 4);
                }
            }
            test_texture->UnlockRect(0);
        }
        // Second mip level (1x1) so the proxy captures a mip chain.
        D3DLOCKED_RECT mip_rect{};
        if (SUCCEEDED(test_texture->LockRect(1, &mip_rect, nullptr, 0))) {
            auto* row = static_cast<uint8_t*>(mip_rect.pBits);
            row[0] = 40;
            row[1] = 80;
            row[2] = 160;
            row[3] = 255;
            test_texture->UnlockRect(1);
        }
        device->SetTexture(0, test_texture);
        // A second texture in slot 1 so the proxy records multiple slots.
        IDirect3DTexture9* second_texture = nullptr;
        if (SUCCEEDED(device->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8,
                                           D3DPOOL_MANAGED, &second_texture,
                                           nullptr)) && second_texture != nullptr) {
            D3DLOCKED_RECT second_rect{};
            if (SUCCEEDED(second_texture->LockRect(0, &second_rect, nullptr, 0))) {
                for (uint32_t y = 0; y < 2; ++y) {
                    auto* row = static_cast<uint8_t*>(second_rect.pBits) +
                                static_cast<size_t>(y) * second_rect.Pitch;
                    for (uint32_t x = 0; x < 2; ++x) {
                        row[x * 4 + 0] = 10;   // B
                        row[x * 4 + 1] = 200;  // G
                        row[x * 4 + 2] = 30;   // R
                        row[x * 4 + 3] = 255;  // A
                    }
                }
                second_texture->UnlockRect(0);
            }
            device->SetTexture(1, second_texture);
            second_texture->Release();
        }
        // Crisp texels so a coordinate offset shows as a colour swap.
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    }
    const float test_constant[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    device->SetVertexShaderConstantF(0, test_constant, 1);
    device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 0),
                  1.0f, 0);
    device->BeginScene();
    device->SetVertexDeclaration(declaration);
    device->SetStreamSource(0, vertex_buffer, 0, sizeof(float) * 5);
    device->SetIndices(index_buffer);
    device->SetVertexShader(vs);
    device->SetPixelShader(ps);
    const HRESULT draw = device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0,
                                                     3, 0, 1);
    // A second draw over a different clear color so a capture index can pick it.
    device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 40, 0, 0),
                  1.0f, 0);
    const HRESULT draw2 = device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0,
                                                      3, 0, 1);
    device->EndScene();
    const HRESULT present_hr = device->Present(nullptr, nullptr, nullptr, nullptr);
    std::printf("draw=0x%08lx draw2=0x%08lx present=0x%08lx\n",
                static_cast<unsigned long>(draw),
                static_cast<unsigned long>(draw2),
                static_cast<unsigned long>(present_hr));

    if (test_texture != nullptr) test_texture->Release();
    if (index_buffer != nullptr) index_buffer->Release();
    if (vertex_buffer != nullptr) vertex_buffer->Release();
    if (declaration != nullptr) declaration->Release();
    if (vs != nullptr) vs->Release();
    if (ps != nullptr) ps->Release();
    device->Release();
    d3d9->Release();
    DestroyWindow(window);
    return 0;
}
