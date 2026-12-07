#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

struct CapturedShader {
    std::string stage;
    std::string entry;
    std::string target;
    std::string source_name;
    std::string bytecode_name;
    std::vector<uint8_t> source;
    std::vector<uint8_t> bytecode;
};

struct AppCaptureResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::string app_path;
    std::string direct_dir;
    std::string proxy_dir;
    std::string capture_path;
    bool capture_file_found = false;
    bool window_on_secondary = false;
    bool window_moved = false;
    int32_t window_x = 0;
    int32_t window_y = 0;
    uint32_t window_width = 0;
    uint32_t window_height = 0;
    int32_t direct_exit_code = -1;
    int32_t proxy_exit_code = -1;
    uint32_t frames_captured = 0;
    uint32_t capture_errors = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    std::string expected_checksum;
    std::string first_checksum;
    std::string last_checksum;
    bool checksums_match = false;
    bool reference_available = false;
    uint32_t reference_width = 0;
    uint32_t reference_height = 0;
    uint32_t reference_format = 0;
    std::string reference_checksum;
    std::vector<uint8_t> reference_pixels; // first D3D11 frame, tightly packed BGRA
    std::vector<CapturedShader> shaders;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Stages the standalone D3D11 test app with and without the proxy DLLs, runs
// both copies, reads the proxy's per-Present capture file and validates the
// captured frame count, extent, format and checksums. No game process is
// involved.
AppCaptureResult RunAppCapture();

json::Value AppCaptureToJson(const AppCaptureResult& result, const std::string& build,
                             const std::string& timestamp);

} // namespace vultra::translate
