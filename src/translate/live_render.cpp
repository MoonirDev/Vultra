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
    return 1;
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
