#include "vultra/translate/frame_sequence.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/translate/frame_capture.hpp"
#include "vultra/translate/shader_probe.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace vultra::translate {
namespace {

std::string ReadText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::ostringstream stream;
    stream << file.rdbuf();
    return stream.str();
}

bool WriteBytes(const std::filesystem::path& path,
                const std::vector<uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    return file.good();
}

std::filesystem::path MakeTempDirectory() {
    const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("vultra-frame-sequence-" + std::to_string(GetCurrentProcessId()) + "-" +
         std::to_string(stamp));
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return path;
}

bool ParseFrameEntries(const std::filesystem::path& base,
                       std::vector<std::pair<uint32_t, std::string>>* entries,
                       std::string* error) {
    const std::string text = ReadText(base / "frame.txt");
    if (text.empty()) {
        *error = "frame.txt is missing or empty";
        return false;
    }
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.rfind("range=", 0) == 0) continue;
        uint32_t ordinal = 0;
        std::string directory;
        std::istringstream fields(line);
        std::string token;
        while (fields >> token) {
            const size_t equals = token.find('=');
            if (equals == std::string::npos) continue;
            const std::string key = token.substr(0, equals);
            const std::string value = token.substr(equals + 1);
            if (key == "draw") {
                ordinal = static_cast<uint32_t>(
                    std::strtoul(value.c_str(), nullptr, 10));
            } else if (key == "dir") {
                directory = value;
            }
        }
        if (directory.empty()) {
            *error = "frame.txt entry has no dir= field";
            return false;
        }
        entries->emplace_back(ordinal, directory);
    }
    if (entries->empty()) {
        *error = "frame.txt has no draw entries";
        return false;
    }
    return true;
}

struct ClearEvent {
    uint32_t at_draw = 0;
    uint32_t rtv_id = 0;
    float color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

std::vector<ClearEvent> LoadClearEvents(const std::filesystem::path& base) {
    std::vector<ClearEvent> events;
    const std::string text = ReadText(base / "frame_events.txt");
    if (text.empty()) return events;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.find("event=clear") == std::string::npos) continue;
        ClearEvent event;
        bool has_draw = false;
        bool has_color = false;
        std::istringstream fields(line);
        std::string token;
        while (fields >> token) {
            const size_t equals = token.find('=');
            if (equals == std::string::npos) continue;
            const std::string key = token.substr(0, equals);
            const std::string value = token.substr(equals + 1);
            if (key == "at_draw") {
                event.at_draw = static_cast<uint32_t>(
                    std::strtoul(value.c_str(), nullptr, 10));
                has_draw = true;
            } else if (key == "rtv_id") {
                event.rtv_id = static_cast<uint32_t>(
                    std::strtoul(value.c_str(), nullptr, 10));
            } else if (key == "color") {
                float rgba[4] = {};
                std::string color = value;
                std::replace(color.begin(), color.end(), ',', ' ');
                std::istringstream color_stream(color);
                if (color_stream >> rgba[0] >> rgba[1] >> rgba[2] >> rgba[3]) {
                    std::memcpy(event.color, rgba, sizeof(rgba));
                    has_color = true;
                }
            }
        }
        if (has_draw && has_color) events.push_back(event);
    }
    return events;
}

} // namespace

FrameSequenceReplayResult RunCapturedFrameSequence(
    const std::string& capture_dir, bool validation, int gpu_index,
    bool perturb_intermediate) {
    FrameSequenceReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "frame-sequence-replay";
    result.perturbed_feed = perturb_intermediate;
    const FrameCaptureValidation frame = ValidateCapturedFrame(capture_dir);
    if (!frame.valid) {
        result.outcome = "unsupported-capture";
        result.error = "frame capture is invalid: " + frame.error;
        return result;
    }
    result.range_start = frame.range_start;
    result.range_end = frame.range_end;
    result.target_groups = frame.target_groups;
    result.chained_pairs = frame.chained_pairs;
    result.draw_count = frame.draw_count;
    result.validation_requested = validation;
    result.gpu_index = gpu_index;
    if (frame.target_groups != 1 ||
        frame.chained_pairs + 1 != frame.draw_count) {
        result.outcome = "unsupported-capture";
        result.error =
            "frame sequence requires one target group with every consecutive "
            "draw chained";
        return result;
    }
    const std::filesystem::path base(capture_dir);
    std::vector<std::pair<uint32_t, std::string>> entries;
    if (!ParseFrameEntries(base, &entries, &result.error)) {
        result.outcome = "unsupported-capture";
        return result;
    }
    const std::vector<ClearEvent> clears = LoadClearEvents(base);
    if (!clears.empty()) {
        for (const auto& draw : frame.draws) {
            if (draw.rtv_id == 0) {
                result.outcome = "unsupported-capture";
                result.error =
                    "clear events require rtv_id in every draw manifest";
                return result;
            }
        }
    }
    result.draw_count = static_cast<uint32_t>(entries.size());
    const std::filesystem::path temp_root = MakeTempDirectory();
    if (temp_root.empty()) {
        result.outcome = "setup-failed";
        result.error = "could not create the sequence temp directory";
        return result;
    }
    struct TempDirGuard {
        std::filesystem::path path;
        ~TempDirGuard() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } temp_guard{temp_root};
    constexpr uintmax_t kMaxSequenceBytes = 1024ull * 1024ull * 1024ull;
    std::vector<uint8_t> previous_pixels;
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        const std::filesystem::path source = base / entry.second;
        const std::filesystem::path target =
            temp_root / ("draw_" + std::to_string(entry.first));
        std::error_code ec;
        uintmax_t source_bytes = 0;
        for (std::filesystem::recursive_directory_iterator it(source, ec), end;
             !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec)) {
                source_bytes += it->file_size(ec);
                if (source_bytes > kMaxSequenceBytes) break;
            }
        }
        if (ec || source_bytes > kMaxSequenceBytes) {
            result.outcome = "unsupported-capture";
            result.error = "frame capture exceeds the 1 GiB sequence cap";
            break;
        }
        std::filesystem::create_directories(target, ec);
        std::filesystem::copy(source, target,
                              std::filesystem::copy_options::recursive |
                                  std::filesystem::copy_options::overwrite_existing,
                              ec);
        if (ec) {
            result.outcome = "setup-failed";
            result.error = "could not copy draw " + std::to_string(entry.first);
            break;
        }
        if (!previous_pixels.empty()) {
            for (const auto& clear : clears) {
                if (clear.at_draw != entry.first) continue;
                if (i >= frame.draws.size() ||
                    clear.rtv_id != frame.draws[i].rtv_id) {
                    continue;
                }
                const auto to_byte = [](float value) {
                    value = std::clamp(value, 0.0f, 1.0f);
                    return static_cast<uint8_t>(value * 255.0f + 0.5f);
                };
                const uint8_t rgba[4] = {to_byte(clear.color[0]),
                                         to_byte(clear.color[1]),
                                         to_byte(clear.color[2]),
                                         to_byte(clear.color[3])};
                for (size_t p = 0; p + 3 < previous_pixels.size(); p += 4) {
                    std::memcpy(previous_pixels.data() + p, rgba, sizeof(rgba));
                }
                ++result.applied_clears;
            }
            std::vector<uint8_t> feed = previous_pixels;
            if (perturb_intermediate && i == 1) {
                // Test-only control: invert the RGB channels of the first
                // replay's output before feeding the next draw. If the next
                // draw consumes the feed, its final comparison must fail.
                for (size_t p = 0; p + 3 < feed.size(); p += 4) {
                    feed[p] ^= 0xFF;
                    feed[p + 1] ^= 0xFF;
                    feed[p + 2] ^= 0xFF;
                }
            }
            if (!WriteBytes(target / "rtv_before.bin", feed)) {
                result.outcome = "setup-failed";
                result.error = "could not write the intermediate before image";
                break;
            }
        }
        const CapturedDrawReplayResult replay = RunCapturedDrawReplay(
            target.string(), validation, false, false, false, gpu_index);
        FrameSequenceDrawResult draw;
        draw.ordinal = entry.first;
        draw.outcome = replay.outcome;
        draw.error = replay.error;
        draw.success = replay.success;
        draw.pixels_match = replay.pixels_match;
        draw.validation_clean = replay.validation_clean;
        draw.validation_error_count = replay.validation_error_count;
        result.validation_clean = result.validation_clean && replay.validation_clean;
        result.validation_error_count += replay.validation_error_count;
        draw.max_delta = replay.max_delta;
        draw.mismatched_pixels = replay.mismatched_pixels;
        draw.rendered_checksum = replay.rendered_checksum;
        draw.reference_checksum = replay.reference_checksum;
        result.draws.push_back(draw);
        if (!replay.success || replay.rendered_pixels.empty()) {
            result.outcome = "replay-failed";
            result.error = "draw " + std::to_string(entry.first) +
                           " did not produce a replay image: " + replay.error;
            break;
        }
        if (replay.pixels_match) ++result.matched_draws;
        previous_pixels = replay.rendered_pixels;
    }
    if (!result.draws.empty()) {
        const FrameSequenceDrawResult& last = result.draws.back();
        result.final_match = last.pixels_match;
        result.final_max_delta = last.max_delta;
        result.final_mismatched_pixels = last.mismatched_pixels;
        result.final_rendered_checksum = last.rendered_checksum;
        result.final_reference_checksum = last.reference_checksum;
    }
    result.success = result.draws.size() == entries.size() &&
                     result.final_match &&
                     (!validation || result.validation_clean);
    result.outcome = result.success ? "frame-sequence-replayed"
                                    : (result.outcome.empty()
                                           ? "frame-sequence-mismatch"
                                           : result.outcome);
    return result;
}

json::Value FrameSequenceToJson(const FrameSequenceReplayResult& result,
                                const std::string& build,
                                const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_frame_sequence");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("capture_dir", result.capture_dir);
    root.Set("range", std::to_string(result.range_start) + "-" +
                          std::to_string(result.range_end));
    root.Set("target_groups", result.target_groups);
    root.Set("chained_pairs", result.chained_pairs);
    root.Set("validation_requested", result.validation_requested);
    root.Set("validation_clean", result.validation_clean);
    root.Set("validation_error_count", result.validation_error_count);
    root.Set("gpu_index", result.gpu_index);
    root.Set("perturbed_feed", result.perturbed_feed);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("draw_count", result.draw_count);
    root.Set("matched_draws", result.matched_draws);
    root.Set("applied_clears", result.applied_clears);
    root.Set("final_match", result.final_match);
    root.Set("final_max_delta", result.final_max_delta);
    root.Set("final_mismatched_pixels", result.final_mismatched_pixels);
    root.Set("final_rendered_checksum",
             json::HexU64(result.final_rendered_checksum));
    root.Set("final_reference_checksum",
             json::HexU64(result.final_reference_checksum));
    root.Set("sequence_caveat",
             "uses the existing per-draw Vulkan replay paths; each later draw "
             "receives the previous rendered pixels as its before image; "
             "between-draw clears are applied from frame_events.txt when rtv_id "
             "matches; copies/resolves are recorded by T-138 but not replayed");
    json::Value draws = json::Value::Array{};
    for (const auto& draw : result.draws) {
        json::Value item = json::Value::Object{};
        item.Set("ordinal", draw.ordinal);
        item.Set("outcome", draw.outcome);
        item.Set("error", draw.error);
        item.Set("success", draw.success);
        item.Set("pixels_match", draw.pixels_match);
        item.Set("validation_clean", draw.validation_clean);
        item.Set("validation_error_count", draw.validation_error_count);
        item.Set("max_delta", draw.max_delta);
        item.Set("mismatched_pixels", draw.mismatched_pixels);
        item.Set("rendered_checksum", json::HexU64(draw.rendered_checksum));
        item.Set("reference_checksum", json::HexU64(draw.reference_checksum));
        draws.Push(std::move(item));
    }
    root.Set("draws", std::move(draws));
    return root;
}

} // namespace vultra::translate
