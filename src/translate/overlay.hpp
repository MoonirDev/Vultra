#pragma once

#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace vultra::translate::detail {

// 5x7 bitmap glyphs for printable ASCII 0x20-0x7E (bit 4 = leftmost),
// one 8x8 atlas cell per glyph.
constexpr uint8_t kOverlayFont[95][7] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},  // 'space'
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04},  // '!'
    {0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00},  // 'quote'
    {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A},  // '#'
    {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04},  // '$'
    {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03},  // '%'
    {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D},  // '&'
    {0x04, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00},  // '''
    {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02},  // '('
    {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08},  // ')'
    {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00},  // '*'
    {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00},  // '+'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x04},  // ','
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00},  // '-'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C},  // '.'
    {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00},  // '/'
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},  // '0'
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},  // '1'
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},  // '2'
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},  // '3'
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},  // '4'
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},  // '5'
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},  // '6'
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},  // '7'
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},  // '8'
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},  // '9'
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00},  // ':'
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08},  // ';'
    {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02},  // '<'
    {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00},  // '='
    {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08},  // '>'
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04},  // '?'
    {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E},  // '@'
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // 'A'
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},  // 'B'
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},  // 'C'
    {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C},  // 'D'
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},  // 'E'
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},  // 'F'
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F},  // 'G'
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // 'H'
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},  // 'I'
    {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C},  // 'J'
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},  // 'K'
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},  // 'L'
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},  // 'M'
    {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},  // 'N'
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},  // 'O'
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},  // 'P'
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D},  // 'Q'
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},  // 'R'
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},  // 'S'
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},  // 'T'
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},  // 'U'
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},  // 'V'
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11},  // 'W'
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},  // 'X'
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04},  // 'Y'
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},  // 'Z'
    {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E},  // '['
    {0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00},  // 'backslash'
    {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E},  // ']'
    {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00},  // '^'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F},  // '_'
    {0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00},  // '`'
    {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F},  // 'a'
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E},  // 'b'
    {0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E},  // 'c'
    {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F},  // 'd'
    {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E},  // 'e'
    {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08},  // 'f'
    {0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E},  // 'g'
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11},  // 'h'
    {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E},  // 'i'
    {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C},  // 'j'
    {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12},  // 'k'
    {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},  // 'l'
    {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11},  // 'm'
    {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11},  // 'n'
    {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E},  // 'o'
    {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10},  // 'p'
    {0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01},  // 'q'
    {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10},  // 'r'
    {0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E},  // 's'
    {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06},  // 't'
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D},  // 'u'
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04},  // 'v'
    {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A},  // 'w'
    {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11},  // 'x'
    {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E},  // 'y'
    {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F},  // 'z'
    {0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02},  // '{'
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},  // '|'
    {0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08},  // '}'
    {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00},  // '~'
};

constexpr uint32_t kOverlayGlyphCount = 95;
constexpr uint32_t kOverlayAtlasCell = 8;
constexpr uint32_t kOverlayAtlasWidth = kOverlayGlyphCount * kOverlayAtlasCell;
constexpr uint32_t kOverlayAtlasHeight = 8;
constexpr uint32_t kOverlayMaxTextChars = 96;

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
        if (color_cb_) color_cb_->Release();
        if (panel_blend_) panel_blend_->Release();
        if (text_vs_) text_vs_->Release();
        if (text_ps_) text_ps_->Release();
        if (text_layout_) text_layout_->Release();
        if (text_vb_) text_vb_->Release();
        if (font_texture_) font_texture_->Release();
        if (font_srv_) font_srv_->Release();
        if (font_sampler_) font_sampler_->Release();
        if (text_blend_) text_blend_->Release();
        if (context_) context_->Release();
        if (device_) device_->Release();
        vs_ = nullptr;
        ps_ = nullptr;
        layout_ = nullptr;
        vb_ = nullptr;
        text_vs_ = nullptr;
        text_ps_ = nullptr;
        text_layout_ = nullptr;
        text_vb_ = nullptr;
        font_texture_ = nullptr;
        font_srv_ = nullptr;
        font_sampler_ = nullptr;
        text_blend_ = nullptr;
        context_ = nullptr;
        device_ = nullptr;
        ready_ = false;
        attempted_ = false;
    }

private:
    static std::string FormatName(DXGI_FORMAT format) {
        switch (format) {
        case DXGI_FORMAT_R8G8B8A8_UNORM: return "RGBA8";
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "RGBA8s";
        case DXGI_FORMAT_B8G8R8A8_UNORM: return "BGRA8";
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "BGRA8s";
        case DXGI_FORMAT_R10G10B10A2_UNORM: return "RGB10A2";
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return "RGBA16F";
        default: return "fmt" + std::to_string(static_cast<unsigned>(format));
        }
    }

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
            "cbuffer PanelColor : register(b0) { float4 color; };\n"
            "float4 main() : SV_Target { return color; }\n";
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
        char position_text[16] = {};
        if (GetEnvironmentVariableA("VULTRA_OVERLAY_POSITION", position_text,
                                    sizeof(position_text)) > 0) {
            if (_stricmp(position_text, "top-right") == 0) overlay_corner_ = 1;
            else if (_stricmp(position_text, "bottom-left") == 0) overlay_corner_ = 2;
            else if (_stricmp(position_text, "bottom-right") == 0) overlay_corner_ = 3;
        }
        char scale_text[8] = {};
        if (GetEnvironmentVariableA("VULTRA_OVERLAY_SCALE", scale_text,
                                    sizeof(scale_text)) > 0) {
            const int scale = std::atoi(scale_text);
            overlay_scale_ = scale >= 2 ? 2u : 1u;
        }
        // The panel quad is rebuilt every frame from the text bounds.
        D3D11_BUFFER_DESC buffer_desc{};
        buffer_desc.ByteWidth = sizeof(float) * 12;
        buffer_desc.Usage = D3D11_USAGE_DYNAMIC;
        buffer_desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        buffer_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&buffer_desc, nullptr, &vb_))) {
            return false;
        }
        D3D11_BUFFER_DESC cb_desc{};
        cb_desc.ByteWidth = 16;
        cb_desc.Usage = D3D11_USAGE_DYNAMIC;
        cb_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&cb_desc, nullptr, &color_cb_))) {
            return false;
        }
        D3D11_BLEND_DESC blend_desc{};
        blend_desc.RenderTarget[0].BlendEnable = TRUE;
        blend_desc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        blend_desc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        blend_desc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        blend_desc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blend_desc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        blend_desc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blend_desc.RenderTarget[0].RenderTargetWriteMask =
            D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device_->CreateBlendState(&blend_desc, &panel_blend_))) {
            return false;
        }
        return InitializeText();
    }

    bool InitializeText() {
        const char* vs_source =
            "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD; };\n"
            "VSOut main(float2 position : POSITION, float2 uv : TEXCOORD) {\n"
            "  VSOut output;\n"
            "  output.pos = float4(position, 0.0, 1.0);\n"
            "  output.uv = uv;\n"
            "  return output;\n"
            "}\n";
        const char* ps_source =
            "Texture2D atlas : register(t0);\n"
            "SamplerState atlas_sampler : register(s0);\n"
            "float4 main(float4 position : SV_Position, float2 uv : TEXCOORD) : SV_Target {\n"
            "  float alpha = atlas.Sample(atlas_sampler, uv).r;\n"
            "  return float4(1.0, 1.0, 1.0, alpha);\n"
            "}\n";
        std::vector<uint8_t> vs_blob;
        std::vector<uint8_t> ps_blob;
        if (!CompileShader(vs_source, "main", "vs_4_0", &vs_blob) ||
            !CompileShader(ps_source, "main", "ps_4_0", &ps_blob)) {
            return false;
        }
        if (FAILED(device_->CreateVertexShader(vs_blob.data(), vs_blob.size(),
                                               nullptr, &text_vs_)) ||
            FAILED(device_->CreatePixelShader(ps_blob.data(), ps_blob.size(),
                                              nullptr, &text_ps_))) {
            return false;
        }
        D3D11_INPUT_ELEMENT_DESC elements[2] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0,
             D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8,
             D3D11_INPUT_PER_VERTEX_DATA, 0}};
        if (FAILED(device_->CreateInputLayout(elements, 2, vs_blob.data(),
                                              vs_blob.size(), &text_layout_))) {
            return false;
        }

        std::vector<uint8_t> atlas(kOverlayAtlasWidth * kOverlayAtlasHeight, 0);
        for (uint32_t glyph = 0; glyph < kOverlayGlyphCount; ++glyph) {
            for (uint32_t row = 0; row < 7; ++row) {
                for (uint32_t column = 0; column < 5; ++column) {
                    if ((kOverlayFont[glyph][row] &
                         (1u << (4 - column))) != 0) {
                        atlas[row * kOverlayAtlasWidth + glyph * kOverlayAtlasCell +
                               column] = 255;
                    }
                }
            }
        }
        D3D11_TEXTURE2D_DESC atlas_desc{};
        atlas_desc.Width = kOverlayAtlasWidth;
        atlas_desc.Height = kOverlayAtlasHeight;
        atlas_desc.MipLevels = 1;
        atlas_desc.ArraySize = 1;
        atlas_desc.Format = DXGI_FORMAT_R8_UNORM;
        atlas_desc.SampleDesc.Count = 1;
        atlas_desc.Usage = D3D11_USAGE_DEFAULT;
        atlas_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA atlas_data{atlas.data(), kOverlayAtlasWidth, 0};
        if (FAILED(device_->CreateTexture2D(&atlas_desc, &atlas_data,
                                            &font_texture_)) ||
            FAILED(device_->CreateShaderResourceView(font_texture_, nullptr,
                                                      &font_srv_))) {
            return false;
        }
        D3D11_SAMPLER_DESC sampler_desc{};
        sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sampler_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device_->CreateSamplerState(&sampler_desc, &font_sampler_))) {
            return false;
        }
        D3D11_BUFFER_DESC text_buffer{};
        text_buffer.ByteWidth =
            kOverlayMaxTextChars * 6 * sizeof(float) * 4;
        text_buffer.Usage = D3D11_USAGE_DYNAMIC;
        text_buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        text_buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&text_buffer, nullptr, &text_vb_))) {
            return false;
        }
        D3D11_BLEND_DESC blend_desc{};
        blend_desc.RenderTarget[0].BlendEnable = TRUE;
        blend_desc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        blend_desc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        blend_desc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        blend_desc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blend_desc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        blend_desc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blend_desc.RenderTarget[0].RenderTargetWriteMask =
            D3D11_COLOR_WRITE_ENABLE_ALL;
        return SUCCEEDED(device_->CreateBlendState(&blend_desc, &text_blend_));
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
        if (SUCCEEDED(hr) && rtv_ != nullptr) CollectAdapterInfo(swapchain);
        return SUCCEEDED(hr) && rtv_ != nullptr;
    }

    void CollectAdapterInfo(IDXGISwapChain* swapchain) {
        if (adapter_name_.empty()) {
            IDXGIDevice* dxgi_device = nullptr;
            if (SUCCEEDED(swapchain->GetDevice(IID_PPV_ARGS(&dxgi_device))) &&
                dxgi_device != nullptr) {
                IDXGIAdapter* adapter = nullptr;
                if (SUCCEEDED(dxgi_device->GetAdapter(&adapter)) &&
                    adapter != nullptr) {
                    DXGI_ADAPTER_DESC adapter_desc{};
                    if (SUCCEEDED(adapter->GetDesc(&adapter_desc))) {
                        std::string name;
                        for (const wchar_t* w = adapter_desc.Description;
                             *w != L'\0'; ++w) {
                            name.push_back(*w >= 0x20 && *w < 0x7F
                                               ? static_cast<char>(*w)
                                               : '?');
                        }
                        adapter_name_ = std::move(name);
                    }
                    adapter->Release();
                }
                dxgi_device->Release();
            }
        }
        IDXGIFactory* factory = nullptr;
        if (SUCCEEDED(swapchain->GetParent(IID_PPV_ARGS(&factory))) &&
            factory != nullptr) {
            uint32_t count = 0;
            IDXGIAdapter* adapter = nullptr;
            while (factory->EnumAdapters(count, &adapter) !=
                   DXGI_ERROR_NOT_FOUND) {
                if (adapter != nullptr) {
                    adapter->Release();
                    adapter = nullptr;
                }
                ++count;
                if (count > 64) break;
            }
            adapter_count_ = count;
            factory->Release();
        }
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
        char message[128] = {};
        std::snprintf(message, sizeof(message),
                      "overlay-draw width=%u height=%u format=%u", width_,
                      height_, static_cast<unsigned>(format_));
        Log(message);

        ID3D11ShaderResourceView* saved_srv = nullptr;
        context_->PSGetShaderResources(0, 1, &saved_srv);
        ID3D11SamplerState* saved_sampler = nullptr;
        context_->PSGetSamplers(0, 1, &saved_sampler);
        UpdateFps();
        char text[48] = {};
        std::snprintf(text, sizeof(text), "FPS %u %.1fms",
                      static_cast<unsigned>(smoothed_fps_ + 0.5),
                      smoothed_fps_ > 0.0 ? 1000.0 / smoothed_fps_ : 0.0);
        char gpu_line[32] = {};
        std::snprintf(gpu_line, sizeof(gpu_line), "GPUS %u", adapter_count_);
        char target_line[48] = {};
        std::snprintf(target_line, sizeof(target_line), "%ux%u %s", width_,
                      height_, FormatName(format_).c_str());
        // Sparkline of the recent frame times, oldest first.
        static constexpr char kRamp[] = " .:-=+*#%@";
        char graph_line[40] = {};
        float peak = 0.0f;
        for (size_t i = 0; i < frame_time_count_; ++i) {
            peak = (std::max)(peak, frame_times_[i]);
        }
        if (peak <= 0.0f) peak = 1.0f;
        for (size_t i = 0; i < frame_time_count_; ++i) {
            const size_t slot = (frame_time_next_ + frame_times_.size() - frame_time_count_ + i) % frame_times_.size();
            const size_t level = static_cast<size_t>(
                frame_times_[slot] / peak * (std::strlen(kRamp) - 1) + 0.5f);
            graph_line[i] = kRamp[(std::min)(level, std::strlen(kRamp) - 1)];
        }
        const float scale = static_cast<float>(overlay_scale_);
        const size_t longest = (std::max)(
            {static_cast<size_t>(std::strlen(text) * 2),
             static_cast<size_t>(adapter_name_.size()),
             static_cast<size_t>(std::strlen(gpu_line)),
             static_cast<size_t>(std::strlen(target_line))});
        const float text_width = static_cast<float>(longest) * 6.0f * scale;
        const float text_x =
            (overlay_corner_ == 1 || overlay_corner_ == 3)
                ? (std::max)(8.0f, static_cast<float>(width_) - text_width - 8.0f)
                : 8.0f;
        const float text_y =
            overlay_corner_ >= 2
                ? static_cast<float>(height_) - (58.0f * scale) - 8.0f
                : 8.0f;
        // Alpha-blended background panel behind the HUD text.
        {
            const float panel_left = text_x - 6.0f * scale;
            const float panel_top = text_y - 4.0f * scale;
            const float panel_right = text_x + text_width + 6.0f * scale;
            const float panel_bottom = text_y + 68.0f * scale;
            const auto to_ndc_x = [this](float px) {
                return px / static_cast<float>(width_) * 2.0f - 1.0f;
            };
            const auto to_ndc_y = [this](float py) {
                return 1.0f - py / static_cast<float>(height_) * 2.0f;
            };
            const float vertices[6][2] = {
                {to_ndc_x(panel_left), to_ndc_y(panel_top)},
                {to_ndc_x(panel_right), to_ndc_y(panel_top)},
                {to_ndc_x(panel_left), to_ndc_y(panel_bottom)},
                {to_ndc_x(panel_right), to_ndc_y(panel_top)},
                {to_ndc_x(panel_right), to_ndc_y(panel_bottom)},
                {to_ndc_x(panel_left), to_ndc_y(panel_bottom)}};
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(context_->Map(vb_, 0, D3D11_MAP_WRITE_DISCARD, 0,
                                        &mapped))) {
                std::memcpy(mapped.pData, vertices, sizeof(vertices));
                context_->Unmap(vb_, 0);
            }
            const float panel_color[4] = {0.05f, 0.05f, 0.10f, 0.75f};
            if (SUCCEEDED(context_->Map(color_cb_, 0, D3D11_MAP_WRITE_DISCARD, 0,
                                        &mapped))) {
                std::memcpy(mapped.pData, panel_color, sizeof(panel_color));
                context_->Unmap(color_cb_, 0);
            }
            context_->PSSetConstantBuffers(0, 1, &color_cb_);
            context_->OMSetBlendState(panel_blend_, nullptr, 0xFFFFFFFFu);
            context_->Draw(6, 0);
            context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        }
        DrawText(text, text_x, text_y, 2.0f * scale);
        if (!adapter_name_.empty()) {
            DrawText(adapter_name_.c_str(), text_x, text_y + 22.0f * scale,
                     scale);
        }
        DrawText(gpu_line, text_x, text_y + 34.0f * scale, scale);
        DrawText(target_line, text_x, text_y + 46.0f * scale, scale);
        if (frame_time_count_ > 0) {
            DrawText(graph_line, text_x, text_y + 58.0f * scale, scale);
        }
        context_->PSSetShaderResources(0, 1, &saved_srv);
        context_->PSSetSamplers(0, 1, &saved_sampler);
        if (saved_srv != nullptr) saved_srv->Release();
        if (saved_sampler != nullptr) saved_sampler->Release();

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

    void UpdateFps() {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (frequency_.QuadPart == 0) QueryPerformanceFrequency(&frequency_);
        if (last_present_.QuadPart != 0 && frequency_.QuadPart != 0) {
            const double dt =
                static_cast<double>(now.QuadPart - last_present_.QuadPart) /
                static_cast<double>(frequency_.QuadPart);
            if (dt > 0.0) {
                const double instant = 1.0 / dt;
                smoothed_fps_ = smoothed_fps_ == 0.0
                                    ? instant
                                    : smoothed_fps_ * 0.9 + instant * 0.1;
            }
        }
        last_present_ = now;
        if (smoothed_fps_ > 0.0) {
            frame_times_[frame_time_next_] =
                static_cast<float>(1000.0 / smoothed_fps_);
            frame_time_next_ = (frame_time_next_ + 1) % frame_times_.size();
            if (frame_time_count_ < frame_times_.size()) ++frame_time_count_;
        }
    }

    void DrawText(const char* text, float x, float y, float scale) {
        if (text_vb_ == nullptr || font_srv_ == nullptr || text_layout_ == nullptr) {
            return;
        }
        struct TextVertex {
            float x, y, u, v;
        };
        std::vector<TextVertex> vertices;
        vertices.reserve(kOverlayMaxTextChars * 6);
        const float glyph_width = 5.0f * scale;
        const float glyph_height = 7.0f * scale;
        const float advance = 6.0f * scale;
        const float u_step = 1.0f / static_cast<float>(kOverlayAtlasWidth);
        const auto to_ndc_x = [this](float px) {
            return px / static_cast<float>(width_) * 2.0f - 1.0f;
        };
        const auto to_ndc_y = [this](float py) {
            return 1.0f - py / static_cast<float>(height_) * 2.0f;
        };
        uint32_t count = 0;
        for (const char* c = text; *c != '\0' && count < kOverlayMaxTextChars;
             ++c, ++count) {
            int glyph = (*c >= 0x20 && *c < 0x7F)
                            ? static_cast<int>(*c - 0x20)
                            : -1;
            if (glyph < 0) continue;
            const float x0 = x + static_cast<float>(count) * advance;
            const float y0 = y;
            const float x1 = x0 + glyph_width;
            const float y1 = y0 + glyph_height;
            const float u0 =
                static_cast<float>(glyph * kOverlayAtlasCell) * u_step;
            const float u1 = u0 + 5.0f * u_step;
            const float v0 = 0.0f;
            const float v1 = 7.0f / static_cast<float>(kOverlayAtlasHeight);
            const float nx0 = to_ndc_x(x0);
            const float nx1 = to_ndc_x(x1);
            const float ny0 = to_ndc_y(y0);
            const float ny1 = to_ndc_y(y1);
            const TextVertex quad[6] = {{nx0, ny0, u0, v0}, {nx1, ny0, u1, v0},
                                       {nx0, ny1, u0, v1}, {nx1, ny0, u1, v0},
                                       {nx1, ny1, u1, v1}, {nx0, ny1, u0, v1}};
            vertices.insert(vertices.end(), quad, quad + 6);
        }
        if (vertices.empty()) return;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context_->Map(text_vb_, 0, D3D11_MAP_WRITE_DISCARD, 0,
                                 &mapped))) {
            return;
        }
        std::memcpy(mapped.pData, vertices.data(),
                    vertices.size() * sizeof(TextVertex));
        context_->Unmap(text_vb_, 0);
        const UINT stride = sizeof(TextVertex);
        const UINT offset = 0;
        context_->IASetVertexBuffers(0, 1, &text_vb_, &stride, &offset);
        context_->IASetInputLayout(text_layout_);
        context_->VSSetShader(text_vs_, nullptr, 0);
        context_->PSSetShader(text_ps_, nullptr, 0);
        context_->PSSetShaderResources(0, 1, &font_srv_);
        context_->PSSetSamplers(0, 1, &font_sampler_);
        context_->OMSetBlendState(text_blend_, nullptr, 0xFFFFFFFFu);
        context_->Draw(static_cast<UINT>(vertices.size()), 0);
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
    ID3D11Buffer* color_cb_ = nullptr;
    ID3D11BlendState* panel_blend_ = nullptr;
    ID3D11VertexShader* text_vs_ = nullptr;
    ID3D11PixelShader* text_ps_ = nullptr;
    ID3D11InputLayout* text_layout_ = nullptr;
    ID3D11Buffer* text_vb_ = nullptr;
    ID3D11Texture2D* font_texture_ = nullptr;
    ID3D11ShaderResourceView* font_srv_ = nullptr;
    ID3D11SamplerState* font_sampler_ = nullptr;
    ID3D11BlendState* text_blend_ = nullptr;
    LARGE_INTEGER frequency_{};
    LARGE_INTEGER last_present_{};
    double smoothed_fps_ = 0.0;
    // Frame-time history for the sparkline (milliseconds).
    std::array<float, 32> frame_times_{};
    size_t frame_time_count_ = 0;
    size_t frame_time_next_ = 0;
    std::string adapter_name_;
    uint32_t adapter_count_ = 0;
    // 0 top-left, 1 top-right, 2 bottom-left, 3 bottom-right.
    uint32_t overlay_corner_ = 0;
    // HUD scale (1 or 2), from VULTRA_OVERLAY_SCALE.
    uint32_t overlay_scale_ = 1;
    UINT width_ = 0;
    UINT height_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
    bool attempted_ = false;
    bool ready_ = false;
};

} // namespace vultra::translate::detail
