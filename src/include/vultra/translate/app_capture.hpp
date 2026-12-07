#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>

namespace vultra::translate {

struct AppCaptureResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::string app_path;
    std::string direct_dir;
    std::string proxy_dir;
    std::string capture_path;
    bool capture_file_found = false;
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
