#include "vultra/translate/d3d11_stencil_probe.hpp"

#include "translate/device_wrapper.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/platform.hpp"

#include <d3d11.h>
#include <dxgi.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_set>
#include <vector>

namespace vultra::translate {
namespace {

std::string ProbeDeviceName(ID3D11Device* device) {
    if (device == nullptr) return {};
    IDXGIDevice* dxgi_device = nullptr;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device))) ||
        dxgi_device == nullptr) {
        return {};
    }
    IDXGIAdapter* adapter = nullptr;
    std::string name;
    if (SUCCEEDED(dxgi_device->GetAdapter(&adapter)) && adapter != nullptr) {
        DXGI_ADAPTER_DESC desc{};
        if (SUCCEEDED(adapter->GetDesc(&desc))) {
            name = platform::Utf8FromWide(desc.Description);
        }
        adapter->Release();
    }
    dxgi_device->Release();
    return name;
}

bool CreateProbeDevice(bool warp, ID3D11Device** device,
                       ID3D11DeviceContext** context, std::string* error) {
    const D3D_DRIVER_TYPE driver =
        warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const HRESULT hr =
        D3D11CreateDevice(nullptr, driver, nullptr, 0, nullptr, 0,
                          D3D11_SDK_VERSION, device, &level, context);
    if (FAILED(hr) || *device == nullptr || *context == nullptr) {
        char text[128] = {};
        std::snprintf(text, sizeof(text),
                      "D3D11CreateDevice(%s) failed, hr=0x%08lX",
                      warp ? "WARP" : "hardware",
                      static_cast<unsigned long>(hr));
        if (error) *error = text;
        if (*context != nullptr) {
            (*context)->Release();
            *context = nullptr;
        }
        if (*device != nullptr) {
            (*device)->Release();
            *device = nullptr;
        }
        return false;
    }
    return true;
}

} // namespace

StencilReadbackProbeResult RunD3D11StencilReadbackProbe(uint32_t width,
                                                        uint32_t height,
                                                        uint32_t stencil_value,
                                                        bool warp) {
    StencilReadbackProbeResult result;
    result.width = width;
    result.height = height;
    result.requested_stencil = stencil_value & 0xFFu;
    result.warp = warp;
    if (width == 0 || height == 0 || width > 8192 || height > 8192) {
        result.error = "probe dimensions must be in 1..8192";
        return result;
    }
    if (stencil_value > 0xFFu) {
        result.error = "probe stencil value must be in 0..255";
        return result;
    }

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    std::string error;
    if (!CreateProbeDevice(warp, &device, &context, &error)) {
        if (warp) {
            result.error = error;
            return result;
        }
        // A machine without a usable hardware D3D11 device can still validate
        // the copy/readback path through WARP.
        result.warp = true;
        if (!CreateProbeDevice(true, &device, &context, &error)) {
            result.error = error;
            return result;
        }
    }
    result.device_name = ProbeDeviceName(device);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    ID3D11Texture2D* texture = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    const auto release = [&]() {
        if (dsv != nullptr) dsv->Release();
        if (texture != nullptr) texture->Release();
        if (context != nullptr) context->Release();
        if (device != nullptr) device->Release();
    };

    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &texture);
    if (FAILED(hr) || texture == nullptr) {
        result.error = "CreateTexture2D(D32_FLOAT_S8X24) failed";
        release();
        return result;
    }
    hr = device->CreateDepthStencilView(texture, nullptr, &dsv);
    if (FAILED(hr) || dsv == nullptr) {
        result.error = "CreateDepthStencilView failed";
        release();
        return result;
    }
    context->ClearDepthStencilView(
        dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f,
        static_cast<UINT8>(result.requested_stencil));
    context->OMSetRenderTargets(0, nullptr, dsv);

    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() /
        ("vultra-stencil-readback-" + std::to_string(GetCurrentProcessId()) + "-" +
         paths::TimestampForFilename());
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        result.error = "failed to create the probe capture directory";
        release();
        return result;
    }
    result.capture_dir = platform::Utf8FromWide(directory.wstring());
    const std::filesystem::path depth_path = directory / "depth_before.bin";

    detail::FullDrawState state;
    state.directory = directory.wstring();
    if (!detail::CaptureDepthStencil(context, depth_path.wstring(), &state, true)) {
        result.error = "CaptureDepthStencil failed";
        std::filesystem::remove_all(directory, ec);
        release();
        return result;
    }

    std::ifstream input(depth_path, std::ios::binary);
    input.seekg(0, std::ios::end);
    const auto end = input.tellg();
    if (end < 0) {
        result.error = "failed to size depth_before.bin";
        std::filesystem::remove_all(directory, ec);
        release();
        return result;
    }
    const auto file_size = static_cast<size_t>(end);
    input.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(file_size);
    if (file_size > 0) {
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(file_size));
    }
    const size_t expected_size =
        static_cast<size_t>(width) * height * 8;
    if (!input.good() && !input.eof()) {
        result.error = "failed to read depth_before.bin";
        std::filesystem::remove_all(directory, ec);
        release();
        return result;
    }
    if (bytes.size() != expected_size) {
        result.error = "depth_before.bin does not match the probe target size";
        std::filesystem::remove_all(directory, ec);
        release();
        return result;
    }

    constexpr uint32_t kDepthOne = 0x3F800000u;
    std::unordered_set<uint8_t> stencil_values;
    for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) {
        const uint8_t stencil = bytes[i * 8 + 4];
        stencil_values.insert(stencil);
        result.observed_stencil = stencil;
        if (stencil != result.requested_stencil) ++result.mismatched_texels;
        uint32_t depth_word = 0;
        std::memcpy(&depth_word, bytes.data() + i * 8, sizeof(depth_word));
        if (depth_word != kDepthOne) ++result.depth_mismatched_texels;
    }
    result.distinct_stencil_values =
        static_cast<uint32_t>(stencil_values.size());
    result.checksum = checksum::Fnv1a64(bytes.data(), bytes.size());
    result.success =
        result.mismatched_texels == 0 && result.depth_mismatched_texels == 0 &&
        state.dsv_ok &&
        state.depth_format ==
            static_cast<uint32_t>(DXGI_FORMAT_D32_FLOAT_S8X24_UINT) &&
        state.depth_width == width && state.depth_height == height;
    if (!result.success) {
        result.error = "D3D11 stencil/depth readback mismatch";
    }
    char stencil_text[8] = {};
    std::snprintf(stencil_text, sizeof(stencil_text), "0x%02X",
                  result.requested_stencil);
    result.note =
        "Clears a synthetic D32_FLOAT_S8X24 texture to depth 1.0 and stencil " +
        std::string(stencil_text) +
        ", then runs the proxy's CaptureDepthStencil copy/staging helper. "
        "Verifies the nonzero stencil byte at texel offset 4 and the float depth "
        "word. This is a capture-path self-test, not a game capture or Vulkan "
        "replay; the temporary capture directory is removed after readback.";
    std::filesystem::remove_all(directory, ec);
    release();
    return result;
}

json::Value StencilReadbackProbeToJson(const StencilReadbackProbeResult& result,
                                       const std::string& build,
                                       const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_d3d11_stencil_readback_probe");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("error", result.error);
    root.Set("device", result.device_name);
    root.Set("capture_dir", result.capture_dir);
    root.Set("warp", result.warp);
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("requested_stencil", result.requested_stencil);
    root.Set("observed_stencil", result.observed_stencil);
    root.Set("mismatched_texels", result.mismatched_texels);
    root.Set("depth_mismatched_texels", result.depth_mismatched_texels);
    root.Set("distinct_stencil_values", result.distinct_stencil_values);
    root.Set("checksum", json::HexU64(result.checksum));
    root.Set("note", result.note);
    return root;
}

} // namespace vultra::translate
