#include "vultra/translate/frame_capture.hpp"

#include "vultra/core/checksum.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace vultra::translate {
namespace {

constexpr uintmax_t kMaxFrameTextBytes = 1024 * 1024;
constexpr uintmax_t kMaxFramePixelBytes = 512ull * 1024ull * 1024ull;

std::string ReadText(const std::filesystem::path& path) {
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > kMaxFrameTextBytes) return {};
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::ostringstream stream;
    stream << file.rdbuf();
    return stream.str();
}

std::vector<uint8_t> ReadBytes(const std::filesystem::path& path) {
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > kMaxFramePixelBytes) return {};
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                std::istreambuf_iterator<char>());
}

std::map<std::string, std::string> ParseManifest(const std::string& text) {
    std::map<std::string, std::string> fields;
    std::istringstream stream(text);
    std::string token;
    while (stream >> token) {
        const size_t equals = token.find('=');
        if (equals == std::string::npos) continue;
        fields[token.substr(0, equals)] = token.substr(equals + 1);
    }
    return fields;
}

bool ParseU32(const std::map<std::string, std::string>& fields,
              const char* key, uint32_t* value) {
    const auto it = fields.find(key);
    if (it == fields.end()) return false;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(it->second.c_str(), &end, 10);
    if (end == it->second.c_str() || *end != 0) return false;
    *value = static_cast<uint32_t>(parsed);
    return true;
}

std::string FieldOrEmpty(const std::map<std::string, std::string>& fields,
                         const char* key) {
    const auto it = fields.find(key);
    return it == fields.end() ? std::string() : it->second;
}

struct FrameEventRecord {
    uint32_t at_draw = 0;
    std::string event;
    uint32_t dst_id = 0;
    uint32_t src_id = 0;
    uint32_t rtv_id = 0;
};

// Inter-draw traffic recorded by the proxy. Missing or oversized logs simply
// explain nothing.
std::vector<FrameEventRecord> ReadFrameEvents(const std::filesystem::path& path) {
    std::vector<FrameEventRecord> events;
    const std::string text = ReadText(path);
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto fields = ParseManifest(line);
        FrameEventRecord record;
        record.event = FieldOrEmpty(fields, "event");
        if (record.event.empty()) continue;
        ParseU32(fields, "at_draw", &record.at_draw);
        ParseU32(fields, "dst_id", &record.dst_id);
        ParseU32(fields, "src_id", &record.src_id);
        ParseU32(fields, "rtv_id", &record.rtv_id);
        events.push_back(std::move(record));
    }
    return events;
}

bool ParseRange(const std::string& text, uint32_t* start, uint32_t* end) {
    const size_t dash = text.find('-');
    if (dash == std::string::npos || dash == 0 || dash + 1 >= text.size()) {
        return false;
    }
    char* first_end = nullptr;
    char* last_end = nullptr;
    const std::string first_text = text.substr(0, dash);
    const std::string last_text = text.substr(dash + 1);
    const unsigned long first = std::strtoul(first_text.c_str(), &first_end, 10);
    const unsigned long last = std::strtoul(last_text.c_str(), &last_end, 10);
    if (first_end == first_text.c_str() || *first_end != 0 ||
        last_end == last_text.c_str() || *last_end != 0 || last < first) {
        return false;
    }
    *start = static_cast<uint32_t>(first);
    *end = static_cast<uint32_t>(last);
    return true;
}

} // namespace

FrameCaptureValidation ValidateCapturedFrame(const std::string& capture_dir) {
    FrameCaptureValidation result;
    result.capture_dir = capture_dir;
    const std::filesystem::path base(capture_dir);
    const std::string frame_text = ReadText(base / "frame.txt");
    if (frame_text.empty()) {
        result.error = "frame.txt is missing or empty";
        return result;
    }
    std::istringstream lines(frame_text);
    std::string line;
    std::vector<std::pair<uint32_t, std::string>> entries;
    bool saw_range = false;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line.rfind("range=", 0) == 0) {
            if (saw_range) {
                result.error = "frame.txt has more than one range= line";
                return result;
            }
            if (!ParseRange(line.substr(6), &result.range_start,
                            &result.range_end)) {
                result.error = "frame.txt range= line is malformed";
                return result;
            }
            saw_range = true;
            continue;
        }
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
            result.error = "frame.txt entry has no dir= field";
            return result;
        }
        if (directory.find("..") != std::string::npos ||
            directory.find(':') != std::string::npos ||
            directory.front() == '\\' || directory.front() == '/') {
            result.error = "frame.txt entry escapes the capture root";
            return result;
        }
        entries.emplace_back(ordinal, directory);
    }
    if (!saw_range) {
        result.error = "frame.txt has no range= header";
        return result;
    }
    const uint64_t expected =
        static_cast<uint64_t>(result.range_end) - result.range_start + 1;
    result.draw_count = static_cast<uint32_t>(entries.size());
    if (entries.size() != expected) {
        result.error = "frame.txt has " + std::to_string(entries.size()) +
                       " draws, expected " + std::to_string(expected) +
                       " for range " + std::to_string(result.range_start) +
                       "-" + std::to_string(result.range_end);
        return result;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].first != result.range_start + i) {
            result.error = "frame.txt draw ordinals are not contiguous from " +
                           std::to_string(result.range_start);
            return result;
        }
    }

    const std::vector<FrameEventRecord> frame_events =
        ReadFrameEvents(base / "frame_events.txt");
    struct GroupState {
        std::vector<uint8_t> last_after;
        uint32_t last_ordinal = 0;
        bool has_last = false;
    };
    std::map<std::string, GroupState> groups;
    bool saw_before = false;
    bool saw_after = false;
    for (const auto& entry : entries) {
        const std::filesystem::path draw_dir = base / entry.second;
        const std::string manifest = ReadText(draw_dir / "manifest.txt");
        if (manifest.empty()) {
            result.error = "draw " + std::to_string(entry.first) +
                           " manifest.txt is missing or too large";
            return result;
        }
        const auto fields = ParseManifest(manifest);
        FrameDrawSummary summary;
        summary.ordinal = entry.first;
        ParseU32(fields, "draw_index", &summary.ordinal);
        uint32_t rtv_ok = 0;
        ParseU32(fields, "rtv_ok", &rtv_ok);
        ParseU32(fields, "rtv_format", &summary.rtv_format);
        ParseU32(fields, "rtv_width", &summary.width);
        ParseU32(fields, "rtv_height", &summary.height);
        ParseU32(fields, "rtv_samples", &summary.samples);
        ParseU32(fields, "depth", &summary.depth);
        const bool has_rtv_id = fields.find("rtv_id") != fields.end();
        if (has_rtv_id && !ParseU32(fields, "rtv_id", &summary.rtv_id)) {
            result.error = "draw " + std::to_string(summary.ordinal) +
                           " has a malformed rtv_id";
            return result;
        }
        const bool has_resource_id =
            fields.find("rtv_resource_id") != fields.end();
        if (has_resource_id &&
            !ParseU32(fields, "rtv_resource_id", &summary.rtv_resource_id)) {
            result.error = "draw " + std::to_string(summary.ordinal) +
                           " has a malformed rtv_resource_id";
            return result;
        }
        summary.vs_hash = FieldOrEmpty(fields, "vs");
        summary.ps_hash = FieldOrEmpty(fields, "ps");
        if (rtv_ok == 0) {
            result.error = "draw " + std::to_string(summary.ordinal) +
                           " has no captured render target (rtv_ok=0)";
            return result;
        }
        const std::vector<uint8_t> before =
            ReadBytes(draw_dir / "rtv_before.bin");
        const std::vector<uint8_t> after = ReadBytes(draw_dir / "rtv_after.bin");
        if (before.empty() || after.empty()) {
            result.error = "draw " + std::to_string(summary.ordinal) +
                           " is missing before/after pixels or they exceed the "
                           "validator limit";
            return result;
        }
        if (before.size() != after.size()) {
            result.error = "draw " + std::to_string(summary.ordinal) +
                           " before/after pixel sizes differ";
            return result;
        }
        summary.has_before = true;
        summary.has_after = true;
        summary.before_checksum =
            vultra::checksum::Fnv1a64(before.data(), before.size());
        summary.after_checksum =
            vultra::checksum::Fnv1a64(after.data(), after.size());
        result.draws.push_back(summary);
        if (result.first_before_checksum == 0) {
            result.first_before_checksum = summary.before_checksum;
        }
        result.last_after_checksum = summary.after_checksum;
        saw_before = true;
        saw_after = true;
        const std::string key =
            summary.rtv_resource_id != 0
                ? "res:" + std::to_string(summary.rtv_resource_id) + "|" +
                      std::to_string(summary.rtv_format) + "|" +
                      std::to_string(summary.width) + "|" +
                      std::to_string(summary.height) + "|" +
                      std::to_string(summary.samples)
                : "shape:" + std::to_string(summary.rtv_format) + "|" +
                      std::to_string(summary.width) + "|" +
                      std::to_string(summary.height) + "|" +
                      std::to_string(summary.samples);
        auto& group = groups[key];
        if (!group.last_after.empty()) {
            if (group.last_after.size() == before.size() &&
                std::memcmp(group.last_after.data(), before.data(),
                            before.size()) == 0) {
                ++result.chained_pairs;
            } else {
                bool explained = false;
                for (const auto& event : frame_events) {
                    if (!group.has_last || event.at_draw < group.last_ordinal ||
                        event.at_draw > summary.ordinal) {
                        continue;
                    }
                    const bool writes_target =
                        event.event.rfind("copy", 0) == 0 &&
                        summary.rtv_resource_id != 0 &&
                        event.dst_id == summary.rtv_resource_id;
                    const bool clears_target =
                        event.event == "clear" && event.rtv_id == summary.rtv_id;
                    if (writes_target || clears_target) {
                        explained = true;
                        break;
                    }
                }
                if (explained) {
                    ++result.explained_breaks;
                } else {
                    ++result.chain_mismatches;
                }
            }
        }
        group.last_after = after;
        group.last_ordinal = summary.ordinal;
        group.has_last = true;
    }
    result.draw_count = static_cast<uint32_t>(result.draws.size());
    result.target_groups = static_cast<uint32_t>(groups.size());
    if (!saw_before || !saw_after) {
        result.error = "frame capture has no render-target before/after pixels";
        return result;
    }
    if (result.chain_mismatches != 0) {
        result.error = "draw chain mismatch";
        return result;
    }
    if (result.chained_pairs == 0) {
        result.error = "no consecutive draws chain on the same target";
        return result;
    }
    result.valid = true;
    return result;
}

json::Value FrameValidationToJson(const FrameCaptureValidation& result,
                                  const std::string& build,
                                  const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_frame_capture");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("capture_dir", result.capture_dir);
    root.Set("range", std::to_string(result.range_start) + "-" +
                          std::to_string(result.range_end));
    root.Set("valid", result.valid);
    root.Set("error", result.error);
    root.Set("draw_count", result.draw_count);
    root.Set("target_groups", result.target_groups);
    root.Set("chained_pairs", result.chained_pairs);
    root.Set("chain_mismatches", result.chain_mismatches);
    root.Set("explained_breaks", result.explained_breaks);
    root.Set("first_before_checksum",
             json::HexU64(result.first_before_checksum));
    root.Set("last_after_checksum", json::HexU64(result.last_after_checksum));
    root.Set("grouping_caveat",
             "targets are grouped by stable rtv_resource_id when present, "
             "otherwise by format/extent/samples; draws without an ID fall "
             "back to shape grouping, so a mixed-ID capture can report more "
             "than one group; valid means the per-group chains are consistent, "
             "not that the frame has a single replayable target");
    json::Value draws = json::Value::Array{};
    for (const auto& draw : result.draws) {
        json::Value item = json::Value::Object{};
        item.Set("ordinal", draw.ordinal);
        item.Set("rtv_format", draw.rtv_format);
        item.Set("width", draw.width);
        item.Set("height", draw.height);
        item.Set("samples", draw.samples);
        item.Set("rtv_id", draw.rtv_id);
        item.Set("rtv_resource_id", draw.rtv_resource_id);
        item.Set("vs", draw.vs_hash);
        item.Set("ps", draw.ps_hash);
        item.Set("has_before", draw.has_before);
        item.Set("has_after", draw.has_after);
        item.Set("before_checksum", json::HexU64(draw.before_checksum));
        item.Set("after_checksum", json::HexU64(draw.after_checksum));
        draws.Push(std::move(item));
    }
    root.Set("draws", std::move(draws));
    return root;
}

} // namespace vultra::translate
