#include "vultra/sdk/vultra_sdk.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

thread_local std::string g_last_error;

void SetLastError(const char* message) { g_last_error = message ? message : ""; }

constexpr uint32_t kFlags =
    VULTRA_SDK_CAP_GPU_ENUMERATION | VULTRA_SDK_CAP_D3D11_DRAW_CAPTURE |
    VULTRA_SDK_CAP_CAPTURED_DRAW_REPLAY | VULTRA_SDK_CAP_FRAME_SEQUENCE_REPLAY |
    VULTRA_SDK_CAP_MULTI_GROUP_SEQUENCE | VULTRA_SDK_CAP_SPLIT_FRAME_REPLAY |
    VULTRA_SDK_CAP_MULTI_GPU_REPLAY | VULTRA_SDK_CAP_EXTERNAL_DXBC_BACKEND |
    VULTRA_SDK_CAP_MRT_REPLAY | VULTRA_SDK_CAP_BC_TEXTURES |
    VULTRA_SDK_CAP_DEPTH_STENCIL_READBACK | VULTRA_SDK_CAP_PRESENT_OVERLAY;

} // namespace

extern "C" {

VultraSdkVersion vultra_sdk_version(void) {
    return VultraSdkVersion{VULTRA_SDK_VERSION_MAJOR, VULTRA_SDK_VERSION_MINOR,
                            VULTRA_SDK_VERSION_PATCH, VULTRA_SDK_ABI_VERSION};
}

const char* vultra_sdk_version_string(void) { return "0.1.0"; }

int vultra_sdk_capabilities(VultraSdkCapabilities* out) {
    if (out == nullptr) {
        SetLastError("capabilities pointer is null");
        return -1;
    }
    if (out->struct_size != sizeof(VultraSdkCapabilities)) {
        SetLastError("struct_size does not match this SDK version");
        return -1;
    }
    VultraSdkCapabilities capabilities{};
    capabilities.struct_size = sizeof(VultraSdkCapabilities);
    capabilities.flags = kFlags;
    capabilities.max_render_targets = 4;
    capabilities.max_texture_slots = 4;
    capabilities.max_sampler_slots = 4;
    capabilities.max_vertex_bindings = 16;
    capabilities.max_external_input_locations = 4;
    capabilities.max_vs_constant_buffers = 4;
    capabilities.max_ps_constant_buffers = 1;
    capabilities.max_sequence_draws = 0; // bounded by the 1 GiB capture cap
    capabilities.general_d3d_translation = 0;
    capabilities.live_multi_gpu_game_rendering = 0;
    capabilities.production_overlay = 0;
    capabilities.stable_api = 0;
    *out = capabilities;
    SetLastError("");
    return 0;
}

int vultra_sdk_capabilities_json(char* buffer, size_t size) {
    VultraSdkCapabilities capabilities{};
    capabilities.struct_size = sizeof(VultraSdkCapabilities);
    if (vultra_sdk_capabilities(&capabilities) != 0) return -1;
    const auto has_flag = [&](uint32_t flag) {
        return (capabilities.flags & flag) != 0;
    };
    char text[1024] = {};
    const int length = std::snprintf(
        text, sizeof(text),
        "{\"sdk_version\":\"%s\",\"abi\":%u,\"experimental\":true,"
        "\"capabilities\":{\"gpu_enumeration\":%s,"
        "\"d3d11_draw_capture\":%s,\"captured_draw_replay\":%s,"
        "\"frame_sequence_replay\":%s,\"multi_group_sequence\":%s,"
        "\"split_frame_replay\":%s,\"multi_gpu_replay\":%s,"
        "\"external_dxbc_backend\":%s,\"mrt_replay\":%s,"
        "\"bc_textures\":%s,\"depth_stencil_readback\":%s,"
        "\"present_overlay\":%s},"
        "\"limits\":{\"max_render_targets\":%u,\"max_texture_slots\":%u,"
        "\"max_sampler_slots\":%u,\"max_vertex_bindings\":%u,"
        "\"max_external_input_locations\":%u,"
        "\"max_vs_constant_buffers\":%u,\"max_ps_constant_buffers\":%u},"
        "\"not_implemented\":{\"general_d3d_translation\":%s,"
        "\"live_multi_gpu_game_rendering\":%s,\"production_overlay\":%s,"
        "\"stable_api\":%s}}",
        vultra_sdk_version_string(), VULTRA_SDK_ABI_VERSION,
        has_flag(VULTRA_SDK_CAP_GPU_ENUMERATION) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_D3D11_DRAW_CAPTURE) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_CAPTURED_DRAW_REPLAY) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_FRAME_SEQUENCE_REPLAY) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_MULTI_GROUP_SEQUENCE) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_SPLIT_FRAME_REPLAY) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_MULTI_GPU_REPLAY) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_EXTERNAL_DXBC_BACKEND) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_MRT_REPLAY) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_BC_TEXTURES) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_DEPTH_STENCIL_READBACK) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_PRESENT_OVERLAY) ? "true" : "false",
        capabilities.max_render_targets, capabilities.max_texture_slots,
        capabilities.max_sampler_slots, capabilities.max_vertex_bindings,
        capabilities.max_external_input_locations,
        capabilities.max_vs_constant_buffers,
        capabilities.max_ps_constant_buffers,
        capabilities.general_d3d_translation ? "true" : "false",
        capabilities.live_multi_gpu_game_rendering ? "true" : "false",
        capabilities.production_overlay ? "true" : "false",
        capabilities.stable_api ? "true" : "false");
    if (length < 0) {
        SetLastError("capability JSON could not be formatted");
        return -1;
    }
    if (buffer == nullptr || size == 0) return length;
    const size_t copy =
        static_cast<size_t>(length) < size - 1 ? static_cast<size_t>(length)
                                              : size - 1;
    std::memcpy(buffer, text, copy);
    buffer[copy] = '\0';
    return length;
}

const char* vultra_sdk_last_error(void) { return g_last_error.c_str(); }

} // extern "C"
