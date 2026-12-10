#include "vultra/translate/frame_capture.hpp"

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

std::string ReadText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::ostringstream stream;
    stream << file.rdbuf();
    return stream.str();
}

std::vector<uint8_t> ReadBytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                std::istreambuf_iterator<char>());
}

uint64_t Fnv1a64(const std::vector<uint8_t>& bytes) {
    uint64_t hash = 1469598103934665603ull;
    for (uint8_t byte : bytes) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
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
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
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
                ordinal = static_cast<uint32_t>(std::strtoul(value.c_str(), nullptr, 10));
            } else if (key == "dir") {
                directory = value;
            }
        }
        if (directory.empty()) {
            result.error = "frame.txt entry has no dir= field";
            return result;
        }
        entries.emplace_back(ordinal, directory);
    }
    if (entries.size() < 2) {
        result.error = "frame capture needs at least two draws";
        return result;
    }

    struct GroupState {
        std::vector<uint8_t> last_after;
    };
    std::map<std::string, GroupState> groups;
    bool saw_before = false;
    bool saw_after = false;
    for (const auto& entry : entries) {
        const std::filesystem::path draw_dir = base / entry.second;
        const std::string manifest = ReadText(draw_dir / "manifest.txt");
        if (manifest.empty()) {
            result.error = "draw " + std::to_string(entry.first) +
                           " manifest.txt is missing";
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
        summary.vs_hash = FieldOrEmpty(fields, "vs");
        summary.ps_hash = FieldOrEmpty(fields, "ps");
        const std::vector<uint8_t> before = ReadBytes(draw_dir / "rtv_before.bin");
        const std::vector<uint8_t> after = ReadBytes(draw_dir / "rtv_after.bin");
        summary.has_before = !before.empty();
        summary.has_after = !after.empty();
        summary.after_checksum = Fnv1a64(after);
        result.draws.push_back(summary);
        if (result.first_before_checksum == 0 && !before.empty()) {
            result.first_before_checksum = Fnv1a64(before);
        }
        if (!after.empty()) result.last_after_checksum = summary.after_checksum;
        if (rtv_ok == 0) continue;
        if (before.empty() || after.empty()) {
            result.error = "draw " + std::to_string(summary.ordinal) +
                           " has rtv_ok=1 but missing before/after pixels";
            return result;
        }
        saw_before = saw_before || !before.empty();
        saw_after = saw_after || !after.empty();
        const std::string key = std::to_string(summary.rtv_format) + "|" +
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
                ++result.chain_mismatches;
            }
        }
        group.last_after = after;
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
    root.Set("valid", result.valid);
    root.Set("error", result.error);
    root.Set("draw_count", result.draw_count);
    root.Set("target_groups", result.target_groups);
    root.Set("chained_pairs", result.chained_pairs);
    root.Set("chain_mismatches", result.chain_mismatches);
    root.Set("first_before_checksum", result.first_before_checksum);
    root.Set("last_after_checksum", result.last_after_checksum);
    json::Value draws = json::Value::Array{};
    for (const auto& draw : result.draws) {
        json::Value item = json::Value::Object{};
        item.Set("ordinal", draw.ordinal);
        item.Set("rtv_format", draw.rtv_format);
        item.Set("width", draw.width);
        item.Set("height", draw.height);
        item.Set("samples", draw.samples);
        item.Set("vs", draw.vs_hash);
        item.Set("ps", draw.ps_hash);
        item.Set("has_before", draw.has_before);
        item.Set("has_after", draw.has_after);
        item.Set("after_checksum", draw.after_checksum);
        draws.Push(std::move(item));
    }
    root.Set("draws", std::move(draws));
    return root;
}

} // namespace vultra::translate
