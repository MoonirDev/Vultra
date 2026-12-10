#include "vultra/translate/shader_probe.hpp"

#include <cstdio>
#include <cstring>
#include <exception>
#include <vector>

namespace {

void WriteError(char* error, size_t error_size, const std::string& message) {
    if (error == nullptr || error_size == 0) return;
    std::snprintf(error, error_size, "%s", message.c_str());
}

} // namespace

extern "C" __declspec(dllexport) unsigned VultraLiveRenderAbiVersion() {
    return 10;
}

extern "C" __declspec(dllexport) int VultraLiveRenderLastValidationEnabled() {
    return vultra::translate::LiveRenderLastValidationEnabled() ? 1 : 0;
}

extern "C" __declspec(dllexport) const char* VultraLiveRenderLastGpuName() {
    return vultra::translate::LiveRenderLastGpuName();
}

extern "C" __declspec(dllexport) unsigned VultraLiveRenderLastValidationErrorCount() {
    return vultra::translate::LiveRenderLastValidationErrorCount();
}

extern "C" __declspec(dllexport) const char* VultraLiveRenderLastTranslator() {
    return vultra::translate::LiveRenderLastTranslator();
}

extern "C" __declspec(dllexport) const char* VultraLiveRenderLastBackendPath() {
    return vultra::translate::LiveRenderLastBackendPath();
}

extern "C" __declspec(dllexport) int VultraLiveRenderLastDenormFallback() {
    return vultra::translate::LiveRenderLastDenormFallback() ? 1 : 0;
}

extern "C" __declspec(dllexport) int VultraLiveRender(const char* capture_dir,
                                                      unsigned char* pixels,
                                                      size_t pixel_buffer_size,
                                                      size_t* written,
                                                      char* error,
                                                      size_t error_size) {
    if (capture_dir == nullptr || pixels == nullptr || written == nullptr) {
        WriteError(error, error_size, "invalid live-render arguments");
        return 0;
    }
    try {
        std::vector<uint8_t> rendered;
        std::string render_error;
        if (!vultra::translate::RenderCapturedDrawPixels(capture_dir, &rendered,
                                                         &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        if (rendered.size() > pixel_buffer_size) {
            WriteError(error, error_size, "live-render output buffer is too small");
            return 0;
        }
        std::memcpy(pixels, rendered.data(), rendered.size());
        *written = rendered.size();
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("live-render exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "live-render unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderShared(
    const char* capture_dir, void* shared_handle, unsigned width, unsigned height,
    unsigned dxgi_format, unsigned long long adapter_luid, int has_adapter_luid,
    int keyed_mutex, unsigned long long* checksum, char* error, size_t error_size) {
    if (capture_dir == nullptr || shared_handle == nullptr || checksum == nullptr) {
        WriteError(error, error_size, "invalid live shared-render arguments");
        return 0;
    }
    try {
        std::string render_error;
        uint64_t hash = 0;
        if (!vultra::translate::RenderCapturedDrawToShared(
                capture_dir, shared_handle, width, height, dxgi_format, adapter_luid,
                has_adapter_luid != 0, keyed_mutex != 0, &hash, &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        *checksum = hash;
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("shared live-render exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "shared live-render unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderSharedGpu(
    const char* capture_dir, void* shared_handle, unsigned width, unsigned height,
    unsigned dxgi_format, unsigned long long adapter_luid, int has_adapter_luid,
    int keyed_mutex, unsigned* checksum, char* error, size_t error_size) {
    if (capture_dir == nullptr || shared_handle == nullptr || checksum == nullptr) {
        WriteError(error, error_size, "invalid live GPU-checksum arguments");
        return 0;
    }
    try {
        std::string render_error;
        vultra::translate::GpuChecksum gpu_checksum;
        if (!vultra::translate::RenderCapturedDrawToSharedGpuChecksum(
                capture_dir, shared_handle, width, height, dxgi_format, adapter_luid,
                has_adapter_luid != 0, keyed_mutex != 0, &gpu_checksum, &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        std::memcpy(checksum, gpu_checksum.values, sizeof(gpu_checksum.values));
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("GPU-checksum live-render exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "GPU-checksum live-render unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderSharedFlaggedLiveBefore(
    const char* capture_dir, void* shared_handle, void* flag_handle,
    void* before_handle, unsigned width, unsigned height, unsigned dxgi_format,
    unsigned long long adapter_luid, int has_adapter_luid, int keyed_mutex,
    const unsigned* expected, char* error, size_t error_size) {
    if (capture_dir == nullptr || shared_handle == nullptr || flag_handle == nullptr ||
        before_handle == nullptr || expected == nullptr) {
        WriteError(error, error_size, "invalid live flagged-render arguments");
        return 0;
    }
    try {
        std::string render_error;
        vultra::translate::GpuChecksum checksum;
        std::memcpy(checksum.values, expected, sizeof(checksum.values));
        if (!vultra::translate::RenderCapturedDrawToSharedFlaggedLiveBefore(
                capture_dir, shared_handle, flag_handle, before_handle, width, height,
                dxgi_format, adapter_luid, has_adapter_luid != 0, keyed_mutex != 0,
                checksum, &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("live-before flagged exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "live-before flagged unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderProbeDepthKmt(
    void* depth_handle, unsigned width, unsigned height,
    unsigned long long adapter_luid, int has_adapter_luid, char* error,
    size_t error_size) {
    if (depth_handle == nullptr) {
        WriteError(error, error_size, "invalid KMT depth probe arguments");
        return 0;
    }
    try {
        std::string probe_error;
        if (!vultra::translate::ProbeLiveDepthKmtImport(
                depth_handle, width, height, adapter_luid,
                has_adapter_luid != 0, &probe_error)) {
            WriteError(error, error_size, probe_error);
            return 0;
        }
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("KMT depth probe exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "KMT depth probe unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderProbeColorKmt(
    void* color_handle, unsigned width, unsigned height, unsigned dxgi_format,
    unsigned long long adapter_luid, int has_adapter_luid, unsigned* checksum,
    char* error, size_t error_size) {
    if (color_handle == nullptr || checksum == nullptr) {
        WriteError(error, error_size, "invalid KMT color probe arguments");
        return 0;
    }
    try {
        std::string probe_error;
        vultra::translate::GpuChecksum gpu_checksum;
        if (!vultra::translate::ProbeLiveColorKmtImport(
                color_handle, width, height, dxgi_format, adapter_luid,
                has_adapter_luid != 0, &gpu_checksum, &probe_error)) {
            WriteError(error, error_size, probe_error);
            return 0;
        }
        std::memcpy(checksum, gpu_checksum.values, sizeof(gpu_checksum.values));
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("KMT color probe exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "KMT color probe unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderApertureSpriteToKmt(
    const char* capture_dir, void* color_handle, unsigned width, unsigned height,
    unsigned dxgi_format, unsigned long long adapter_luid, int has_adapter_luid,
    unsigned* checksum, char* error, size_t error_size) {
    if (capture_dir == nullptr || color_handle == nullptr || checksum == nullptr) {
        WriteError(error, error_size, "invalid Aperture sprite-to-KMT arguments");
        return 0;
    }
    try {
        std::string render_error;
        vultra::translate::GpuChecksum gpu_checksum;
        if (!vultra::translate::RenderCapturedApertureSpriteToKmt(
                capture_dir, color_handle, width, height, dxgi_format,
                adapter_luid, has_adapter_luid != 0, &gpu_checksum,
                &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        std::memcpy(checksum, gpu_checksum.values, sizeof(gpu_checksum.values));
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("Aperture sprite-to-KMT exception: ") +
                       exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "Aperture sprite-to-KMT unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderSharedFlaggedLiveResources(
    const char* capture_dir, void* shared_handle, void* flag_handle,
    void* before_handle, void* bundle_texture, unsigned bundle_width,
    unsigned bundle_height, unsigned vb_offset, unsigned vb_size, unsigned ib_offset,
    unsigned ib_size, unsigned cb0_offset, unsigned cb0_size, unsigned cb1_offset,
    unsigned cb1_size, unsigned cb2_offset, unsigned cb2_size, unsigned width,
    unsigned height, unsigned dxgi_format, unsigned long long adapter_luid,
    int has_adapter_luid, int keyed_mutex, const unsigned* expected, char* error,
    size_t error_size) {
    if (capture_dir == nullptr || shared_handle == nullptr || flag_handle == nullptr ||
        before_handle == nullptr || bundle_texture == nullptr || expected == nullptr) {
        WriteError(error, error_size, "invalid live-resources arguments");
        return 0;
    }
    try {
        std::string render_error;
        vultra::translate::GpuChecksum checksum;
        std::memcpy(checksum.values, expected, sizeof(checksum.values));
        if (!vultra::translate::RenderCapturedDrawToSharedFlaggedLiveResources(
                capture_dir, shared_handle, flag_handle, before_handle,
                bundle_texture, bundle_width, bundle_height, vb_offset, vb_size,
                ib_offset, ib_size, cb0_offset, cb0_size, cb1_offset, cb1_size,
                cb2_offset, cb2_size, width, height, dxgi_format, adapter_luid,
                has_adapter_luid != 0, keyed_mutex != 0, checksum, &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("live-resources exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "live-resources unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderSharedFlaggedLiveDepth(
    const char* capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, unsigned width, unsigned height,
    unsigned dxgi_format, unsigned long long adapter_luid, int has_adapter_luid,
    const unsigned* expected, char* error, size_t error_size) {
    if (capture_dir == nullptr || color_handle == nullptr ||
        flag_handle == nullptr || before_handle == nullptr ||
        depth_handle == nullptr || expected == nullptr) {
        WriteError(error, error_size, "invalid live-depth arguments");
        return 0;
    }
    try {
        std::string render_error;
        vultra::translate::GpuChecksum checksum;
        std::memcpy(checksum.values, expected, sizeof(checksum.values));
        if (!vultra::translate::RenderCapturedDepthBackgroundToSharedLive(
                capture_dir, color_handle, flag_handle, before_handle, depth_handle,
                width, height, dxgi_format, adapter_luid, has_adapter_luid != 0,
                checksum, &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("live-depth exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "live-depth unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int
VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided(
    const char* capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, void* bundle_texture,
    unsigned bundle_width, unsigned bundle_height, const unsigned* vb_offset,
    const unsigned* vb_size, const unsigned* vb_stride, unsigned ib_offset,
    unsigned ib_size, const unsigned* cb_offset, const unsigned* cb_size,
    unsigned width, unsigned height, unsigned dxgi_format,
    unsigned long long adapter_luid, int has_adapter_luid,
    const unsigned* expected, char* error, size_t error_size) {
    if (capture_dir == nullptr || color_handle == nullptr ||
        flag_handle == nullptr || before_handle == nullptr ||
        depth_handle == nullptr || bundle_texture == nullptr ||
        vb_offset == nullptr || vb_size == nullptr || vb_stride == nullptr ||
        cb_offset == nullptr || cb_size == nullptr || expected == nullptr) {
        WriteError(error, error_size, "invalid live-depth-resources arguments");
        return 0;
    }
    try {
        std::string render_error;
        vultra::translate::GpuChecksum checksum;
        std::memcpy(checksum.values, expected, sizeof(checksum.values));
        if (!vultra::translate::RenderCapturedDepthBackgroundToSharedLiveResources(
                capture_dir, color_handle, flag_handle, before_handle, depth_handle,
                bundle_texture, bundle_width, bundle_height, vb_offset, vb_size,
                vb_stride, ib_offset, ib_size, cb_offset, cb_size, width, height,
                dxgi_format, adapter_luid, has_adapter_luid != 0, checksum,
                &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("live-depth-resources exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "live-depth-resources unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int
VultraLiveRenderSharedFlaggedLiveDepthReference(
    const char* capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, void* reference_handle,
    void* bundle_texture, unsigned bundle_width, unsigned bundle_height,
    const unsigned* vb_offset, const unsigned* vb_size,
    const unsigned* vb_stride, unsigned ib_offset, unsigned ib_size,
    const unsigned* cb_offset, const unsigned* cb_size, unsigned width,
    unsigned height, unsigned dxgi_format, unsigned long long adapter_luid,
    int has_adapter_luid, char* error, size_t error_size) {
    if (capture_dir == nullptr || color_handle == nullptr ||
        flag_handle == nullptr || before_handle == nullptr ||
        depth_handle == nullptr || reference_handle == nullptr ||
        bundle_texture == nullptr || vb_offset == nullptr ||
        vb_size == nullptr || vb_stride == nullptr || cb_offset == nullptr ||
        cb_size == nullptr) {
        WriteError(error, error_size, "invalid live-depth-reference arguments");
        return 0;
    }
    try {
        std::string render_error;
        if (!vultra::translate::RenderCapturedDepthBackgroundToSharedLiveReference(
                capture_dir, color_handle, flag_handle, before_handle, depth_handle,
                reference_handle, bundle_texture, bundle_width, bundle_height,
                vb_offset, vb_size, vb_stride, ib_offset, ib_size, cb_offset,
                cb_size, width, height, dxgi_format, adapter_luid,
                has_adapter_luid != 0, &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("live-depth-reference exception: ") +
                       exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "live-depth-reference unknown exception");
        return 0;
    }
}

extern "C" __declspec(dllexport) int VultraLiveRenderSharedFlagged(
    const char* capture_dir, void* shared_handle, void* flag_handle, unsigned width,
    unsigned height, unsigned dxgi_format, unsigned long long adapter_luid,
    int has_adapter_luid, int keyed_mutex, const unsigned* expected, char* error,
    size_t error_size) {
    if (capture_dir == nullptr || shared_handle == nullptr || flag_handle == nullptr ||
        expected == nullptr) {
        WriteError(error, error_size, "invalid live flagged-render arguments");
        return 0;
    }
    try {
        std::string render_error;
        vultra::translate::GpuChecksum checksum;
        std::memcpy(checksum.values, expected, sizeof(checksum.values));
        if (!vultra::translate::RenderCapturedDrawToSharedFlagged(
                capture_dir, shared_handle, flag_handle, width, height, dxgi_format,
                adapter_luid, has_adapter_luid != 0, keyed_mutex != 0, checksum,
                &render_error)) {
            WriteError(error, error_size, render_error);
            return 0;
        }
        return 1;
    } catch (const std::exception& exception) {
        WriteError(error, error_size,
                   std::string("flagged live-render exception: ") + exception.what());
        return 0;
    } catch (...) {
        WriteError(error, error_size, "flagged live-render unknown exception");
        return 0;
    }
}
