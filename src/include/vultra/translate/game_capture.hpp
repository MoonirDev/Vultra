#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>

namespace vultra::translate {

struct GameCaptureResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::string game_path;
    std::string game_dir;
    std::string game_args;
    std::string capture_path;
    bool require_shaders = false;
    bool proxies_staged = false;
    bool stale_proxies_removed = false;
    bool process_started = false;
    bool process_exited = false;
    bool terminated = false;
    int32_t exit_code = -1;
    bool capture_file_found = false;
    uint32_t frames_captured = 0;
    uint32_t distinct_checksums = 0;
    uint32_t capture_errors = 0;
    std::string capture_end_reason;
    bool secondary_display_found = false;
    bool game_window_on_secondary = false;
    bool game_window_moved = false;
    int32_t game_window_x = 0;
    int32_t game_window_y = 0;
    uint32_t game_window_width = 0;
    uint32_t game_window_height = 0;
    uint32_t relaunched_processes_terminated = 0;
    bool frame_capture_ok = false;
    bool shader_capture_ok = false;
    uint32_t shaders_captured = 0;
    uint32_t vs_shaders = 0;
    uint32_t ps_shaders = 0;
    uint32_t cs_shaders = 0;
    uint32_t gs_shaders = 0;
    uint32_t hs_shaders = 0;
    uint32_t ds_shaders = 0;
    uint64_t shader_bytes = 0;
    uint64_t distinct_shader_bytes = 0;
    uint32_t distinct_shader_hashes = 0;
    uint64_t shader_inventory_checksum = 0;
    bool shader_inventory_complete = false;
    uint32_t invalid_shader_entries = 0;
    std::string shader_capture_error;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    std::string first_checksum;
    std::string last_checksum;
    uint32_t min_frames = 0;
    uint32_t timeout_seconds = 0;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Stages the proxy DLLs beside a real game executable, launches the game with
// the caller's arguments, waits for captured frames and/or a DXBC manifest,
// terminates the game, removes the proxies and validates the output. Frame mode
// checks count, extent/format, distinct checksums and capture errors. Shader
// mode validates every manifest entry against its file size/hash and requires
// VS+PS; `frame_capture_ok` is reported separately so a static loading screen
// does not hide a valid inventory. This runs a real game unmodified; it does not
// bypass DRM or anti-cheat and does not compare against a reference frame.
GameCaptureResult RunGameCapture(const std::string& game_exe, const std::string& game_args,
                                 bool require_shaders = false);

json::Value GameCaptureToJson(const GameCaptureResult& result, const std::string& build,
                              const std::string& timestamp);

} // namespace vultra::translate
