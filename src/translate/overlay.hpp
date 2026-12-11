#pragma once

#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace vultra::translate::detail {

// Minimal experimental in-game overlay. When VULTRA_OVERLAY=1 it draws a
// small colored quad into the top-left corner of the swapchain backbuffer
// immediately before Present, inside the game process. It is off by default
// and restores the D3D11 pipeline state it touches. VULTRA_OVERLAY_DUMP=<path>
// writes the post-overlay backbuffer as raw RGBA rows for validation.
class VultraOverlay {
public:
    ~VultraOverlay() { Shutdown(); }

    void BeforePresent(IDXGISwapChain* swapchain) {
        if (swapchain == nullptr || !Enabled()) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!ready_ && !attempted_) {
            attempted_ = true;
            ready_ = Initialize(swapchain);
            Log(ready_ ? "overlay=ready" : "overlay=init-failed");
        }
        if (!ready_) return;
        Draw();
        DumpIfRequested();
    }

    void OnResize() {
        std::lock_guard<std::mutex> lock(mutex_);
        ReleaseTarget();
    }

    void Shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        ReleaseTarget();
        if (vs_) vs_->Release();
        if (ps_) ps_->Release();
        if (layout_) layout_->Release();
        if (vb_) vb_->Release();
        if (context_) context_->Release();
        if (device_) device_->Release();
        vs_ = nullptr;
        ps_ = nullptr;
        layout_ = nullptr;
        vb_ = nullptr;
        context_ = nullptr;
        device_ = nullptr;
        ready_ = false;
        attempted_ = false;
    }

private:
    static bool Enabled() {
        char value[8] = {};
        const DWORD length =
            GetEnvironmentVariableA("VULTRA_OVERLAY", value, sizeof(value));
        return length > 0 && value[0] == '1';
    }

    static void Log(const std::string& text) {
        char path[MAX_PATH] = {};
        const DWORD length = GetEnvironmentVariableA(
            "VULTRA_OVERLAY_LOG", path, sizeof(path));
        if (length == 0 || length >= sizeof(path)) return;
        HANDLE file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ,
                                  nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                  nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        const std::string line = text + "\n";
        DWORD written = 0;
        WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written,
                  nullptr);
        CloseHandle(file);
    }

    bool Initialize(IDXGISwapChain* swapchain) {
        IDXGIDevice* dxgi_device = nullptr;
        if (FAILED(swapchain->GetDevice(IID_PPV_ARGS(&dxgi_device))) ||
            dxgi_device == nullptr) {
            return false;
        }
        ID3D11Device* device = nullptr;
        const HRESULT hr = dxgi_device->QueryInterface(IID_PPV_ARGS(&device));
        dxgi_device->Release();
        if (FAILED(hr) || device == nullptr) return false;
        device_ = device;
        device_->GetImmediateContext(&context_);
        if (context_ == nullptr) return false;

        // Shaders are compiled at runtime from the system d3dcompiler_47.dll,
        // the same external compiler the game uses; nothing is bundled.
        const char* vs_source =
            "float4 main(float2 position : POSITION) : SV_Position {\n"
            "  return float4(position, 0.0, 1.0);\n"
            "}\n";
        const char* ps_source =
            "float4 main() : SV_Target { return float4(0.1, 0.9, 0.2, 1.0); }\n";
        std::vector<uint8_t> vs_blob;
        std::vector<uint8_t> ps_blob;
        if (!CompileShader(vs_source, "main", "vs_4_0", &vs_blob) ||
            !CompileShader(ps_source, "main", "ps_4_0", &ps_blob)) {
            return false;
        }
        if (FAILED(device_->CreateVertexShader(vs_blob.data(), vs_blob.size(),
                                               nullptr, &vs_)) ||
            FAILED(device_->CreatePixelShader(ps_blob.data(), ps_blob.size(),
                                              nullptr, &ps_))) {
            return false;
        }
        D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,
                                           0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
        if (FAILED(device_->CreateInputLayout(&element, 1, vs_blob.data(),
                                              vs_blob.size(), &layout_))) {
            return false;
        }
        // Top-left quad in clip space.
        const float vertices[6][2] = {
            {-1.0f, 1.0f},  {-0.5f, 1.0f},  {-1.0f, 0.5f},
            {-0.5f, 1.0f},  {-0.5f, 0.5f},  {-1.0f, 0.5f}};
        D3D11_BUFFER_DESC buffer_desc{};
        buffer_desc.ByteWidth = sizeof(vertices);
        buffer_desc.Usage = D3D11_USAGE_IMMUTABLE;
        buffer_desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA initial{};
        initial.pSysMem = vertices;
        return SUCCEEDED(device_->CreateBuffer(&buffer_desc, &initial, &vb_));
    }

    bool CompileShader(const char* source, const char* entry, const char* model,
                       std::vector<uint8_t>* blob) {
        HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
        if (compiler == nullptr) return false;
        using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*,
                                          ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
                                          ID3DBlob**, ID3DBlob**);
        const auto compile =
            reinterpret_cast<CompileFn>(GetProcAddress(compiler, "D3DCompile"));
        if (compile == nullptr) {
            FreeLibrary(compiler);
            return false;
        }
        ID3DBlob* code = nullptr;
        ID3DBlob* errors = nullptr;
        const HRESULT hr = compile(source, std::strlen(source), "overlay.hlsl",
                                   nullptr, nullptr, entry, model,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code,
                                   &errors);
        if (errors != nullptr) {
            Log(std::string("overlay-compile: ") +
                (errors->GetBufferPointer() != nullptr
                     ? static_cast<const char*>(errors->GetBufferPointer())
                     : ""));
            errors->Release();
        }
        if (FAILED(hr) || code == nullptr) {
            if (code != nullptr) code->Release();
            FreeLibrary(compiler);
            return false;
        }
        const auto* data = static_cast<const uint8_t*>(code->GetBufferPointer());
        blob->assign(data, data + code->GetBufferSize());
        code->Release();
        FreeLibrary(compiler);
        return true;
    }

    bool EnsureTarget(IDXGISwapChain* swapchain) {
        if (rtv_ != nullptr) return true;
        ID3D11Texture2D* backbuffer = nullptr;
        if (FAILED(swapchain->GetBuffer(0, IID_PPV_ARGS(&backbuffer))) ||
            backbuffer == nullptr) {
            return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        backbuffer->GetDesc(&desc);
        width_ = desc.Width;
        height_ = desc.Height;
        format_ = desc.Format;
        const HRESULT hr = device_->CreateRenderTargetView(backbuffer, nullptr,
                                                           &rtv_);
        backbuffer->Release();
        return SUCCEEDED(hr) && rtv_ != nullptr;
    }

    void ReleaseTarget() {
        if (rtv_ != nullptr) {
            rtv_->Release();
            rtv_ = nullptr;
        }
    }

    void Draw() {
        IDXGISwapChain* swapchain = swapchain_;
        if (swapchain == nullptr) return;
        if (!EnsureTarget(swapchain)) return;

        ID3D11RenderTargetView* saved_rtv = nullptr;
        ID3D11DepthStencilView* saved_dsv = nullptr;
        context_->OMGetRenderTargets(1, &saved_rtv, &saved_dsv);
        ID3D11BlendState* saved_blend = nullptr;
        FLOAT blend_factor[4] = {};
        UINT sample_mask = 0;
        context_->OMGetBlendState(&saved_blend, blend_factor, &sample_mask);
        ID3D11DepthStencilState* saved_depth = nullptr;
        UINT stencil_ref = 0;
        context_->OMGetDepthStencilState(&saved_depth, &stencil_ref);
        ID3D11InputLayout* saved_layout = nullptr;
        context_->IAGetInputLayout(&saved_layout);
        D3D11_PRIMITIVE_TOPOLOGY saved_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        context_->IAGetPrimitiveTopology(&saved_topology);
        ID3D11Buffer* saved_vb = nullptr;
        UINT saved_stride = 0;
        UINT saved_offset = 0;
        context_->IAGetVertexBuffers(0, 1, &saved_vb, &saved_stride,
                                     &saved_offset);
        ID3D11VertexShader* saved_vs = nullptr;
        context_->VSGetShader(&saved_vs, nullptr, nullptr);
        ID3D11PixelShader* saved_ps = nullptr;
        context_->PSGetShader(&saved_ps, nullptr, nullptr);

        UINT saved_viewport_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        D3D11_VIEWPORT saved_viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
        context_->RSGetViewports(&saved_viewport_count, saved_viewports);
        ID3D11RasterizerState* saved_rasterizer = nullptr;
        context_->RSGetState(&saved_rasterizer);
        ID3D11RasterizerState* overlay_rasterizer = nullptr;
        D3D11_RASTERIZER_DESC rasterizer_desc{};
        rasterizer_desc.FillMode = D3D11_FILL_SOLID;
        rasterizer_desc.CullMode = D3D11_CULL_NONE;
        rasterizer_desc.DepthClipEnable = TRUE;
        if (device_->CreateRasterizerState(&rasterizer_desc,
                                         &overlay_rasterizer) == S_OK) {
            context_->RSSetState(overlay_rasterizer);
        }
        const FLOAT blend_constant[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const D3D11_VIEWPORT overlay_viewport = {
            0.0f, 0.0f, static_cast<FLOAT>(width_), static_cast<FLOAT>(height_),
            0.0f, 1.0f};
        context_->RSSetViewports(1, &overlay_viewport);
        context_->OMSetRenderTargets(1, &rtv_, nullptr);
        context_->OMSetBlendState(nullptr, blend_constant, 0xFFFFFFFFu);
        context_->OMSetDepthStencilState(nullptr, 0);
        context_->IASetInputLayout(layout_);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const UINT stride = sizeof(float) * 2;
        const UINT offset = 0;
        context_->IASetVertexBuffers(0, 1, &vb_, &stride, &offset);
        context_->VSSetShader(vs_, nullptr, 0);
        context_->PSSetShader(ps_, nullptr, 0);
        context_->Draw(6, 0);
        char message[128] = {};
        std::snprintf(message, sizeof(message),
                      "overlay-draw width=%u height=%u format=%u", width_,
                      height_, static_cast<unsigned>(format_));
        Log(message);

        context_->OMSetRenderTargets(1, &saved_rtv, saved_dsv);
        context_->OMSetBlendState(saved_blend, blend_factor, sample_mask);
        context_->OMSetDepthStencilState(saved_depth, stencil_ref);
        context_->IASetInputLayout(saved_layout);
        context_->IASetPrimitiveTopology(saved_topology);
        context_->IASetVertexBuffers(0, 1, &saved_vb, &saved_stride,
                                     &saved_offset);
        context_->VSSetShader(saved_vs, nullptr, 0);
        context_->PSSetShader(saved_ps, nullptr, 0);
        context_->RSSetState(saved_rasterizer);
        context_->RSSetViewports(saved_viewport_count, saved_viewports);
        if (overlay_rasterizer != nullptr) overlay_rasterizer->Release();
        if (saved_rasterizer != nullptr) saved_rasterizer->Release();
        if (saved_rtv != nullptr) saved_rtv->Release();
        if (saved_dsv != nullptr) saved_dsv->Release();
        if (saved_blend != nullptr) saved_blend->Release();
        if (saved_depth != nullptr) saved_depth->Release();
        if (saved_layout != nullptr) saved_layout->Release();
        if (saved_vb != nullptr) saved_vb->Release();
        if (saved_vs != nullptr) saved_vs->Release();
        if (saved_ps != nullptr) saved_ps->Release();
    }

    void DumpIfRequested() {
        char path[MAX_PATH] = {};
        const DWORD length = GetEnvironmentVariableA(
            "VULTRA_OVERLAY_DUMP", path, sizeof(path));
        if (length == 0 || length >= sizeof(path)) return;
        const bool bgra = format_ == DXGI_FORMAT_B8G8R8A8_UNORM ||
                          format_ == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        const bool rgba = format_ == DXGI_FORMAT_R8G8B8A8_UNORM ||
                          format_ == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        if (!bgra && !rgba) {
            Log("overlay-dump=unsupported-format");
            return;
        }
        ID3D11Resource* resource = nullptr;
        rtv_->GetResource(&resource);
        if (resource == nullptr) return;
        ID3D11Texture2D* texture = nullptr;
        resource->QueryInterface(IID_PPV_ARGS(&texture));
        resource->Release();
        if (texture == nullptr) return;
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        D3D11_TEXTURE2D_DESC staging = desc;
        staging.Usage = D3D11_USAGE_STAGING;
        staging.BindFlags = 0;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging.MiscFlags = 0;
        ID3D11Texture2D* readback = nullptr;
        if (FAILED(device_->CreateTexture2D(&staging, nullptr, &readback)) ||
            readback == nullptr) {
            texture->Release();
            return;
        }
        context_->CopyResource(readback, texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context_->Map(readback, 0, D3D11_MAP_READ, 0, &mapped))) {
            FILE* file = nullptr;
            if (fopen_s(&file, path, "wb") == 0 && file != nullptr) {
                const auto* rows = static_cast<const uint8_t*>(mapped.pData);
                for (UINT y = 0; y < desc.Height; ++y) {
                    const uint8_t* row = rows + static_cast<size_t>(y) * mapped.RowPitch;
                    if (rgba) {
                        fwrite(row, 1, static_cast<size_t>(desc.Width) * 4, file);
                    } else {
                        for (UINT x = 0; x < desc.Width; ++x) {
                            const uint8_t bgra_pixel[4] = {row[x * 4 + 2],
                                                          row[x * 4 + 1],
                                                          row[x * 4 + 0],
                                                          row[x * 4 + 3]};
                            fwrite(bgra_pixel, 1, 4, file);
                        }
                    }
                }
                fclose(file);
                Log("overlay-dump=ok");
            }
            context_->Unmap(readback, 0);
        }
        readback->Release();
        texture->Release();
    }

public:
    // The swapchain wrapper sets this before Present so the overlay can fetch
    // the current backbuffer.
    void SetSwapChain(IDXGISwapChain* swapchain) { swapchain_ = swapchain; }

private:
    std::mutex mutex_;
    IDXGISwapChain* swapchain_ = nullptr;
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ID3D11RenderTargetView* rtv_ = nullptr;
    ID3D11VertexShader* vs_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;
    ID3D11InputLayout* layout_ = nullptr;
    ID3D11Buffer* vb_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    bool attempted_ = false;
    bool ready_ = false;
};

} // namespace vultra::translate::detail
