#include "vultra/sdk/vultra_sdk.h"

#include "vultra/translate/d3d9_shader.hpp"
#include "vultra/translate/frame_capture.hpp"
#include "vultra/translate/image_export.hpp"
#include "vultra/translate/frame_sequence.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/core/version.hpp"
#include "vultra/benchmark/live_shared_harness.hpp"
#include "vultra/translate/shader_probe.hpp"
#include "vultra/core/json.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

thread_local std::string g_last_error;

void SetLastError(const char* message) { g_last_error = message ? message : ""; }

constexpr uint32_t kFlags =
    VULTRA_SDK_CAP_GPU_ENUMERATION | VULTRA_SDK_CAP_D3D11_DRAW_CAPTURE |
    VULTRA_SDK_CAP_CAPTURED_DRAW_REPLAY | VULTRA_SDK_CAP_FRAME_SEQUENCE_REPLAY |
    VULTRA_SDK_CAP_MULTI_GROUP_SEQUENCE | VULTRA_SDK_CAP_SPLIT_FRAME_REPLAY |
    VULTRA_SDK_CAP_MULTI_GPU_REPLAY | VULTRA_SDK_CAP_EXTERNAL_DXBC_BACKEND |
    VULTRA_SDK_CAP_MRT_REPLAY | VULTRA_SDK_CAP_BC_TEXTURES |
    VULTRA_SDK_CAP_DEPTH_STENCIL_READBACK | VULTRA_SDK_CAP_PRESENT_OVERLAY |
    VULTRA_SDK_CAP_D3D9_SUBSET_TRANSLATION | VULTRA_SDK_CAP_CROSS_GPU_HANDOFF |
    VULTRA_SDK_CAP_LIVE_DEPTH_REPLACEMENT |
    VULTRA_SDK_CAP_CHAINED_CROSS_GPU_HANDOFF;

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
    capabilities.max_texture_slots = 8;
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
        "\"present_overlay\":%s,\"d3d9_subset_translation\":%s,"
        "\"cross_gpu_handoff\":%s,\"live_depth_replacement\":%s,"
        "\"chained_cross_gpu_handoff\":%s},"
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
        has_flag(VULTRA_SDK_CAP_D3D9_SUBSET_TRANSLATION) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_CROSS_GPU_HANDOFF) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_LIVE_DEPTH_REPLACEMENT) ? "true" : "false",
        has_flag(VULTRA_SDK_CAP_CHAINED_CROSS_GPU_HANDOFF) ? "true" : "false",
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

int vultra_sdk_read_capture_pixels(const char* capture_dir, uint32_t target,
                                  uint8_t* buffer, size_t capacity) {
    if (capture_dir == nullptr || capture_dir[0] == '\0') {
        SetLastError("capture_dir is required");
        return -1;
    }
    if (target > 3) {
        SetLastError("target must be 0-3");
        return -1;
    }
    const std::filesystem::path root =
        vultra::platform::WideFromUtf8(capture_dir);
    const auto manifest =
        vultra::platform::ReadTextFile(root / L"manifest.txt");
    if (!manifest.has_value()) {
        SetLastError("manifest.txt is missing");
        return -1;
    }
    uint32_t width = 0;
    uint32_t height = 0;
    {
        std::istringstream stream(*manifest);
        std::string token;
        while (stream >> token) {
            const size_t equals = token.find('=');
            if (equals == std::string::npos) continue;
            const std::string key = token.substr(0, equals);
            const std::string value = token.substr(equals + 1);
            try {
                if (key == "rtv_width") width = static_cast<uint32_t>(std::stoul(value));
                else if (key == "rtv_height") height = static_cast<uint32_t>(std::stoul(value));
            } catch (const std::exception&) {
                SetLastError("manifest has a malformed extent");
                return -1;
            }
        }
    }
    if (width == 0 || height == 0) {
        SetLastError("manifest has no render-target extent");
        return -1;
    }
    const std::string name =
        target == 0 ? "rtv_after.bin"
                    : "rtv" + std::to_string(target) + "_after.bin";
    std::ifstream input(root / vultra::platform::WideFromUtf8(name),
                        std::ios::binary | std::ios::ate);
    if (!input) {
        SetLastError(("the captured target is missing: " + name).c_str());
        return -1;
    }
    const auto size = input.tellg();
    const size_t expected = static_cast<size_t>(width) * height * 4;
    if (size <= 0 || static_cast<size_t>(size) != expected) {
        SetLastError("captured target size does not match the manifest");
        return -1;
    }
    if (buffer != nullptr && capacity > 0) {
        input.seekg(0, std::ios::beg);
        const size_t copy = expected < capacity ? expected : capacity;
        input.read(reinterpret_cast<char*>(buffer),
                   static_cast<std::streamsize>(copy));
        if (!input) {
            SetLastError("could not read the captured target");
            return -1;
        }
    }
    SetLastError("");
    return static_cast<int>(expected);
}

int vultra_sdk_translate_d3d9_shader(const uint8_t* bytecode,
                                    size_t bytecode_size, uint32_t pixel_stage,
                                    uint8_t* spirv, size_t spirv_capacity,
                                    VultraSdkShaderResult* result) {
    if (result == nullptr) {
        SetLastError("result pointer is null");
        return -1;
    }
    if (result->struct_size != sizeof(VultraSdkShaderResult)) {
        SetLastError("result struct_size does not match this SDK version");
        return -1;
    }
    *result = VultraSdkShaderResult{};
    result->struct_size = sizeof(VultraSdkShaderResult);
    if (bytecode == nullptr || bytecode_size == 0) {
        SetLastError("bytecode is required");
        return -1;
    }
    if (spirv == nullptr && spirv_capacity != 0) {
        SetLastError("spirv pointer is null but a capacity was given");
        return -1;
    }
    const std::vector<uint8_t> input(bytecode, bytecode + bytecode_size);
    const vultra::translate::D3d9ShaderTranslation translation =
        vultra::translate::TranslateD3d9Shader(input, pixel_stage != 0);
    result->success = translation.success ? 1 : 0;
    result->instruction_count = translation.instruction_count;
    result->spirv_bytes = static_cast<uint32_t>(translation.spirv.size());
    std::snprintf(result->error, sizeof(result->error), "%s",
                  translation.error.c_str());
    if (translation.success && spirv != nullptr && spirv_capacity > 0) {
        const size_t copy = translation.spirv.size() < spirv_capacity
                                ? translation.spirv.size()
                                : spirv_capacity;
        std::memcpy(spirv, translation.spirv.data(), copy);
    }
    SetLastError("");
    return 0;
}

int vultra_sdk_replay_live_shared(const char* capture_dir,
                                 const char* shader_dir,
                                 const VultraSdkLiveSharedOptions* options,
                                 VultraSdkLiveSharedResult* result) {
    if (result == nullptr) {
        SetLastError("result pointer is null");
        return -1;
    }
    if (result->struct_size != sizeof(VultraSdkLiveSharedResult)) {
        SetLastError("result struct_size does not match this SDK version");
        return -1;
    }
    *result = VultraSdkLiveSharedResult{};
    result->struct_size = sizeof(VultraSdkLiveSharedResult);
    if (capture_dir == nullptr || capture_dir[0] == '\0') {
        SetLastError("capture_dir is required");
        return -1;
    }
    VultraSdkLiveSharedOptions defaults{};
    defaults.struct_size = sizeof(VultraSdkLiveSharedOptions);
    defaults.gpu_index = 0;
    options = options != nullptr ? options : &defaults;
    if (options->struct_size != sizeof(VultraSdkLiveSharedOptions)) {
        SetLastError("options struct_size does not match this SDK version");
        return -1;
    }
    try {
        const vultra::bench::LiveSharedHarnessResult harness =
            vultra::bench::RunLiveSharedHarness(
                capture_dir,
                options->gpu_index < 0 ? 0u
                                       : static_cast<uint32_t>(options->gpu_index),
                options->validation != 0, shader_dir != nullptr ? shader_dir : "",
                (options->flags & VULTRA_SDK_REPLAY_EXTERNAL_BACKEND) != 0,
                options->depth_live != 0 && options->depth_reference != 0,
                options->depth_live != 0, options->poison_before != 0,
                options->depth_reference != 0);
        result->success = harness.success ? 1 : 0;
        result->reference_match = harness.reference_match ? 1 : 0;
        result->flag_match = harness.flag_match ? 1 : 0;
        result->validation_clean = harness.validation_clean ? 1 : 0;
        result->mismatched_bytes = static_cast<uint32_t>(harness.mismatched_bytes);
        result->max_delta = harness.max_delta;
        result->validation_error_count = harness.validation_error_count;
        std::snprintf(result->error, sizeof(result->error), "%s",
                      harness.error.c_str());
    } catch (const std::exception& failure) {
        SetLastError(failure.what());
        return -1;
    } catch (...) {
        SetLastError("unknown failure during live-shared replay");
        return -1;
    }
    SetLastError("");
    return 0;
}

namespace {

int CopyJsonOut(const std::string& json, char* buffer, size_t size) {
    if (buffer == nullptr || size == 0) {
        return static_cast<int>(json.size());
    }
    const size_t copy = json.size() < size - 1 ? json.size() : size - 1;
    std::memcpy(buffer, json.data(), copy);
    buffer[copy] = '\0';
    return static_cast<int>(json.size());
}

} // namespace

int vultra_sdk_describe_capture_json(const char* capture_dir, char* buffer,
                                    size_t size) {
    if (capture_dir == nullptr || capture_dir[0] == '\0') {
        SetLastError("capture_dir is required");
        return -1;
    }
    const std::filesystem::path root_path =
        vultra::platform::WideFromUtf8(capture_dir);
    const auto manifest =
        vultra::platform::ReadTextFile(root_path / L"manifest.txt");
    if (!manifest.has_value()) {
        SetLastError("manifest.txt is missing");
        return -1;
    }
    vultra::json::Value root = vultra::json::Value::Object{};
    root.Set("capture_dir", capture_dir);
    vultra::json::Value fields = vultra::json::Value::Object{};
    std::istringstream stream(*manifest);
    std::string token;
    while (stream >> token) {
        const size_t equals = token.find('=');
        if (equals == std::string::npos || equals == 0) continue;
        fields.Set(token.substr(0, equals), token.substr(equals + 1));
    }
    root.Set("manifest", std::move(fields));
    vultra::json::Value files = vultra::json::Value::Object{};
    for (const char* name : {"vb.bin", "ib.bin", "texture.bin", "rtv_before.bin",
                             "rtv_after.bin", "depth_before.bin", "depth_after.bin",
                             "ps_cb0.bin", "vs_cb0.bin", "frame.txt"}) {
        std::error_code ec;
        files.Set(name, std::filesystem::exists(
                            root_path / vultra::platform::WideFromUtf8(name), ec));
    }
    root.Set("files", std::move(files));
    const std::string json = vultra::json::Serialize(root, false);
    SetLastError("");
    return CopyJsonOut(json, buffer, size);
}

int vultra_sdk_write_bmp(const char* path, uint32_t width, uint32_t height,
                        const uint8_t* rgba) {
    if (path == nullptr || path[0] == '\0' || rgba == nullptr ||
        width == 0 || height == 0) {
        SetLastError("path, pixels and a non-zero extent are required");
        return -1;
    }
    const size_t size = static_cast<size_t>(width) * height * 4;
    const std::vector<uint8_t> pixels(rgba, rgba + size);
    std::string error;
    if (!vultra::translate::WriteBmp32(
            std::filesystem::path(vultra::platform::WideFromUtf8(path)), width,
            height, pixels, &error)) {
        SetLastError(error.c_str());
        return -1;
    }
    SetLastError("");
    return 0;
}

int vultra_sdk_validate_frame_capture_json(const char* capture_dir,
                                          char* buffer, size_t size) {
    if (capture_dir == nullptr || capture_dir[0] == '\0') {
        SetLastError("capture_dir is required");
        return -1;
    }
    try {
        const vultra::translate::FrameCaptureValidation frame =
            vultra::translate::ValidateCapturedFrame(capture_dir);
        const std::string json = vultra::json::Serialize(
            vultra::translate::FrameValidationToJson(
                frame, vultra::BuildInfoSummary(), ""),
            false);
        if (buffer == nullptr || size == 0) {
            return static_cast<int>(json.size());
        }
        const size_t copy = json.size() < size - 1 ? json.size() : size - 1;
        std::memcpy(buffer, json.data(), copy);
        buffer[copy] = '\0';
        SetLastError("");
        return static_cast<int>(json.size());
    } catch (const std::exception& failure) {
        SetLastError(failure.what());
        return -1;
    } catch (...) {
        SetLastError("unknown failure during frame capture validation");
        return -1;
    }
}

int vultra_sdk_enumerate_gpus(VultraSdkGpuInfo* gpus, uint32_t capacity,
                             uint32_t* count) {
    if (count == nullptr) {
        SetLastError("count pointer is null");
        return -1;
    }
    *count = 0;
    vultra::vk::Loader loader;
    std::string error;
    if (!loader.Initialize(&error)) {
        SetLastError(error.c_str());
        return -1;
    }
    vultra::vk::Instance::Options options;
    auto instance = vultra::vk::Instance::Create(loader, options, &error);
    if (!instance) {
        SetLastError(error.c_str());
        return -1;
    }
    const std::vector<vultra::gpu::GpuInfo> enumerated =
        instance->EnumerateGpus(&error);
    if (gpus == nullptr) {
        *count = static_cast<uint32_t>(enumerated.size());
        SetLastError("");
        return 0;
    }
    uint32_t written = 0;
    for (const auto& gpu : enumerated) {
        if (written >= capacity) break;
        VultraSdkGpuInfo& info = gpus[written];
        if (info.struct_size != sizeof(VultraSdkGpuInfo)) {
            SetLastError("GPU info struct_size does not match this SDK version");
            return -1;
        }
        info = VultraSdkGpuInfo{};
        info.struct_size = sizeof(VultraSdkGpuInfo);
        info.index = gpu.index;
        info.vendor_id = gpu.vendor_id;
        info.device_id = gpu.device_id;
        info.device_type = static_cast<uint32_t>(gpu.device_type);
        info.api_version = gpu.api_version;
        info.driver_version = gpu.driver_version;
        info.usable = gpu.usable_for_benchmark() ? 1u : 0u;
        info.device_local_memory = gpu.device_local_memory;
        info.total_memory = gpu.total_memory;
        std::snprintf(info.name, sizeof(info.name), "%s", gpu.name.c_str());
        std::snprintf(info.vendor, sizeof(info.vendor), "%s",
                      gpu.vendor_name.c_str());
        std::snprintf(info.driver, sizeof(info.driver), "%s",
                      gpu.driver_name.c_str());
        ++written;
    }
    *count = written;
    SetLastError("");
    return 0;
}

int vultra_sdk_replay_captured_draw(const char* capture_dir,
                                   const char* shader_dir,
                                   const VultraSdkReplayOptions* options,
                                   VultraSdkReplayResult* result) {
    if (result == nullptr) {
        SetLastError("result pointer is null");
        return -1;
    }
    if (result->struct_size != sizeof(VultraSdkReplayResult)) {
        SetLastError("result struct_size does not match this SDK version");
        return -1;
    }
    *result = VultraSdkReplayResult{};
    result->struct_size = sizeof(VultraSdkReplayResult);
    if (capture_dir == nullptr || capture_dir[0] == '\0') {
        SetLastError("capture_dir is required");
        return -1;
    }
    VultraSdkReplayOptions defaults{};
    defaults.struct_size = sizeof(VultraSdkReplayOptions);
    defaults.gpu_index = -1;
    defaults.tile_count = 1;
    if (options == nullptr) {
        options = &defaults;
    } else if (options->struct_size != sizeof(VultraSdkReplayOptions)) {
        SetLastError("options struct_size does not match this SDK version");
        return -1;
    }
    const bool external =
        (options->flags & VULTRA_SDK_REPLAY_EXTERNAL_BACKEND) != 0;
    if (external && (shader_dir == nullptr || shader_dir[0] == '\0')) {
        SetLastError("shader_dir is required for the external backend");
        return -1;
    }
    if (options->tile_count > 64) {
        SetLastError("tile_count exceeds 64");
        return -1;
    }
    if (options->gpu_count > 8) {
        SetLastError("gpu_count exceeds 8");
        return -1;
    }
    std::vector<int> tile_gpus;
    for (uint32_t i = 0; i < options->gpu_count; ++i) {
        tile_gpus.push_back(options->gpu_indices[i]);
    }
    const std::string shader_directory = shader_dir ? shader_dir : "";
    try {
        const vultra::translate::CapturedDrawReplayResult replay =
            vultra::translate::RunCapturedDrawReplay(
                capture_dir, options->validation != 0, false, false, false,
                options->gpu_index, shader_directory, external,
                options->tile_count == 0 ? 1 : options->tile_count, tile_gpus,
                true,
                (options->flags & VULTRA_SDK_REPLAY_EDGE_TOLERANCE) != 0,
                (options->flags & VULTRA_SDK_REPLAY_INTERPOLATION_TOLERANCE) != 0);
        result->success = replay.success ? 1 : 0;
        result->pixels_match = replay.pixels_match ? 1 : 0;
        result->depth_match = replay.depth_match ? 1 : 0;
        result->stencil_match = replay.stencil_match ? 1 : 0;
        result->validation_clean = replay.validation_clean ? 1 : 0;
        result->mismatched_pixels = replay.mismatched_pixels;
        result->max_delta = replay.max_delta;
        result->validation_error_count = replay.validation_error_count;
        result->tile_count = options->tile_count == 0 ? 1 : options->tile_count;
        result->rendered_checksum = replay.rendered_checksum;
        result->reference_checksum = replay.reference_checksum;
        result->depth_rendered_checksum = replay.depth_rendered_checksum;
        result->depth_reference_checksum = replay.depth_reference_checksum;
        result->stencil_rendered_checksum = replay.stencil_rendered_checksum;
        result->stencil_reference_checksum = replay.stencil_reference_checksum;
        std::snprintf(result->error, sizeof(result->error), "%s",
                      replay.error.c_str());
    } catch (const std::exception& failure) {
        SetLastError(failure.what());
        return -1;
    } catch (...) {
        SetLastError("unknown failure during captured draw replay");
        return -1;
    }
    SetLastError("");
    return 0;
}

int vultra_sdk_replay_frame_sequence(const char* capture_dir,
                                    const char* shader_dir,
                                    const char* image_path,
                                    const VultraSdkSequenceOptions* options,
                                    VultraSdkSequenceResult* result) {
    if (result == nullptr) {
        SetLastError("result pointer is null");
        return -1;
    }
    if (result->struct_size != sizeof(VultraSdkSequenceResult)) {
        SetLastError("result struct_size does not match this SDK version");
        return -1;
    }
    *result = VultraSdkSequenceResult{};
    result->struct_size = sizeof(VultraSdkSequenceResult);
    if (capture_dir == nullptr || capture_dir[0] == '\0') {
        SetLastError("capture_dir is required");
        return -1;
    }
    VultraSdkSequenceOptions defaults{};
    defaults.struct_size = sizeof(VultraSdkSequenceOptions);
    defaults.gpu_index = -1;
    if (options == nullptr) {
        options = &defaults;
    } else if (options->struct_size != sizeof(VultraSdkSequenceOptions)) {
        SetLastError("options struct_size does not match this SDK version");
        return -1;
    }
    const bool external =
        (options->flags & VULTRA_SDK_REPLAY_EXTERNAL_BACKEND) != 0;
    if (external && (shader_dir == nullptr || shader_dir[0] == '\0')) {
        SetLastError("shader_dir is required for the external backend");
        return -1;
    }
    if (options->gpu_count > 8) {
        SetLastError("gpu_count exceeds 8");
        return -1;
    }
    std::vector<int> gpu_assignment;
    for (uint32_t i = 0; i < options->gpu_count; ++i) {
        gpu_assignment.push_back(options->gpu_indices[i]);
    }
    try {
        const vultra::translate::FrameSequenceReplayResult replay =
            vultra::translate::RunCapturedFrameSequence(
                capture_dir, options->validation != 0, options->gpu_index,
                false, image_path != nullptr ? image_path : std::string(),
                shader_dir != nullptr ? shader_dir : std::string(), external,
                gpu_assignment, options->multi_group != 0);
        result->success = replay.success ? 1 : 0;
        result->final_match = replay.final_match ? 1 : 0;
        result->validation_clean = replay.validation_clean ? 1 : 0;
        result->draw_count = replay.draw_count;
        result->matched_draws = replay.matched_draws;
        result->target_groups = replay.target_groups;
        result->applied_clears = replay.applied_clears;
        result->skipped_clears = replay.skipped_clears;
        result->unhandled_events = replay.unhandled_events;
        result->validation_error_count = replay.validation_error_count;
        result->final_rendered_checksum = replay.final_rendered_checksum;
        result->final_reference_checksum = replay.final_reference_checksum;
        std::snprintf(result->error, sizeof(result->error), "%s",
                      replay.error.c_str());
    } catch (const std::exception& failure) {
        SetLastError(failure.what());
        return -1;
    } catch (...) {
        SetLastError("unknown failure during frame sequence replay");
        return -1;
    }
    SetLastError("");
    return 0;
}


int vultra_sdk_replay_chain(const char* first_capture_dir,
                            const char* second_capture_dir, const char* shader_dir,
                            const VultraSdkChainOptions* options,
                            VultraSdkChainResult* result) {
    if (first_capture_dir == nullptr || second_capture_dir == nullptr ||
        result == nullptr) {
        SetLastError("chain arguments are null");
        return -1;
    }
    if (result->struct_size != sizeof(VultraSdkChainResult)) {
        SetLastError("result struct_size does not match this SDK version");
        return -1;
    }
    VultraSdkChainOptions defaults{};
    defaults.struct_size = sizeof(defaults);
    defaults.first_gpu_index = 0;
    defaults.second_gpu_index = 1;
    const VultraSdkChainOptions& chain = options != nullptr ? *options : defaults;
    if (chain.struct_size != sizeof(VultraSdkChainOptions)) {
        SetLastError("options struct_size does not match this SDK version");
        return -1;
    }
    if (chain.first_gpu_index < 0 || chain.second_gpu_index < -1 ||
        chain.first_gpu_index == chain.second_gpu_index) {
        SetLastError("chain needs two distinct GPU indices");
        return -1;
    }
    const bool external = (chain.flags & VULTRA_SDK_CHAIN_EXTERNAL_BACKEND) != 0;
    if (external && (shader_dir == nullptr || shader_dir[0] == '\0')) {
        SetLastError("the external backend needs a shader directory");
        return -1;
    }
    const auto harness = vultra::bench::RunLiveSharedHarness(
        first_capture_dir, static_cast<uint32_t>(chain.first_gpu_index), false,
        shader_dir != nullptr ? shader_dir : std::string(), external,
        /*flag_test=*/true, /*depth_live=*/false, /*poison_before=*/false,
        /*depth_reference=*/false, second_capture_dir,
        static_cast<int>(chain.second_gpu_index),
        chain.chain2_capture_dir != nullptr ? chain.chain2_capture_dir
                                            : std::string(),
        chain.chain3_capture_dir != nullptr ? chain.chain3_capture_dir
                                            : std::string(),
        chain.chain4_capture_dir != nullptr ? chain.chain4_capture_dir
                                            : std::string(),
        chain.chain5_capture_dir != nullptr ? chain.chain5_capture_dir
                                            : std::string());
    result->chain_match = harness.chain_match ? 1 : 0;
    result->chain2_match = harness.chain2_match ? 1 : 0;
    result->chain3_match = harness.chain3_match ? 1 : 0;
    result->chain4_match = harness.chain4_match ? 1 : 0;
    result->chain5_match = harness.chain5_match ? 1 : 0;
    result->cross_match = harness.cross_match ? 1 : 0;
    result->cross_chain2_match = harness.cross_chain2_match ? 1 : 0;
    result->cross_chain3_match = harness.cross_chain3_match ? 1 : 0;
    result->cross_chain4_match = harness.cross_chain4_match ? 1 : 0;
    result->cross_chain5_match = harness.cross_chain5_match ? 1 : 0;
    result->host_round_trip_match =
        harness.chain_host_matching_rows > 0 &&
                harness.chain_host_mismatched_bytes == 0
            ? 1
            : 0;
    result->first_flag_value = harness.chain_flag_value;
    result->cross_flag_value = harness.cross_flag_value;
    std::snprintf(result->error, sizeof(result->error), "%s",
                  harness.error.c_str());
    if (!harness.success) {
        SetLastError(harness.error.c_str());
        return -1;
    }
    SetLastError("");
    return 0;
}
} // extern "C"
