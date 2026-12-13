#include "vultra/translate/frame_sequence.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/translate/frame_capture.hpp"
#include "vultra/translate/image_export.hpp"
#include "vultra/translate/shader_probe.hpp"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <string>
#include <unordered_map>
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

bool ReadBytes(const std::filesystem::path& path, std::vector<uint8_t>* bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    if (size <= 0 || size > 64ll * 1024 * 1024) return false;
    file.seekg(0, std::ios::beg);
    bytes->resize(static_cast<size_t>(size));
    file.read(reinterpret_cast<char*>(bytes->data()), size);
    return file.good() || file.eof();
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

enum class FrameEventType {
    Clear,
    CopyResource,
    CopySubresource,
    Resolve,
    Unknown,
};

struct FrameEvent {
    uint32_t at_draw = 0;
    FrameEventType type = FrameEventType::Unknown;
    uint32_t rtv_id = 0;
    uint32_t dst_id = 0;
    uint32_t src_id = 0;
    uint32_t dst_sub = 0;
    uint32_t src_sub = 0;
    uint32_t format = 0;
    float color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool has_draw = false;
    bool has_color = false;
    bool has_ids = false;
    bool malformed = false;
};

bool ParseEventU32(const std::string& text, uint32_t* value) {
    if (text.empty()) return false;
    uint32_t parsed = 0;
    const auto result =
        std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (result.ec != std::errc() ||
        result.ptr != text.data() + text.size()) {
        return false;
    }
    *value = parsed;
    return true;
}

const char* FrameEventTypeName(FrameEventType type) {
    switch (type) {
    case FrameEventType::Clear:
        return "clear";
    case FrameEventType::CopyResource:
        return "copy_resource";
    case FrameEventType::CopySubresource:
        return "copy_subresource";
    case FrameEventType::Resolve:
        return "resolve";
    default:
        return "unknown";
    }
}

std::vector<FrameEvent> LoadFrameEvents(const std::filesystem::path& base) {
    std::vector<FrameEvent> events;
    const std::string text = ReadText(base / "frame_events.txt");
    if (text.empty()) return events;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        FrameEvent event;
        bool saw_dst = false;
        bool saw_src = false;
        bool saw_event = false;
        bool saw_rtv = false;
        std::istringstream fields(line);
        std::string token;
        while (fields >> token) {
            const size_t equals = token.find('=');
            if (equals == std::string::npos) continue;
            const std::string key = token.substr(0, equals);
            const std::string value = token.substr(equals + 1);
            if (key == "at_draw") {
                event.has_draw = true;
                if (!ParseEventU32(value, &event.at_draw)) {
                    event.malformed = true;
                }
            } else if (key == "event") {
                saw_event = true;
                if (value == "clear") {
                    event.type = FrameEventType::Clear;
                } else if (value == "copy_resource") {
                    event.type = FrameEventType::CopyResource;
                } else if (value == "copy_subresource") {
                    event.type = FrameEventType::CopySubresource;
                } else if (value == "resolve") {
                    event.type = FrameEventType::Resolve;
                } else {
                    event.type = FrameEventType::Unknown;
                }
            } else if (key == "rtv_id") {
                saw_rtv = true;
                if (!ParseEventU32(value, &event.rtv_id)) {
                    event.malformed = true;
                }
            } else if (key == "dst_id") {
                saw_dst = true;
                if (!ParseEventU32(value, &event.dst_id)) {
                    event.malformed = true;
                }
            } else if (key == "src_id") {
                saw_src = true;
                if (!ParseEventU32(value, &event.src_id)) {
                    event.malformed = true;
                }
            } else if (key == "dst_sub") {
                if (!ParseEventU32(value, &event.dst_sub)) {
                    event.malformed = true;
                }
            } else if (key == "src_sub") {
                if (!ParseEventU32(value, &event.src_sub)) {
                    event.malformed = true;
                }
            } else if (key == "format") {
                if (!ParseEventU32(value, &event.format)) {
                    event.malformed = true;
                }
            } else if (key == "color") {
                float rgba[4] = {};
                std::string color = value;
                std::replace(color.begin(), color.end(), ',', ' ');
                std::istringstream color_stream(color);
                if (color_stream >> rgba[0] >> rgba[1] >> rgba[2] >> rgba[3]) {
                    color_stream >> std::ws;
                    if (!color_stream.eof()) {
                        event.malformed = true;
                    } else {
                        std::memcpy(event.color, rgba, sizeof(rgba));
                        event.has_color = true;
                    }
                } else {
                    event.malformed = true;
                }
            }
        }
        if (!event.has_draw || !saw_event) {
            event.malformed = true;
        }
        if (event.type == FrameEventType::Clear && !event.has_color) {
            event.malformed = true;
        }
        if (event.type == FrameEventType::Clear && !saw_rtv) {
            event.malformed = true;
        }
        event.has_ids = saw_dst && saw_src;
        events.push_back(event);
    }
    return events;
}

struct AppliedClear {
    uint32_t ordinal = 0;
    float color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

} // namespace

FrameSequenceReplayResult RunCapturedFrameSequence(
    const std::string& capture_dir, bool validation, int gpu_index,
    bool perturb_intermediate, const std::string& image_path,
    const std::string& shader_dir, bool external_backend,
    const std::vector<int>& gpu_assignment, bool multi_group) {
    FrameSequenceReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "frame-sequence-replay";
    result.perturbed_feed = perturb_intermediate;
    result.external_backend = external_backend;
    result.shader_dir = shader_dir;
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
    result.multi_group = multi_group;
    if (!multi_group) {
        if (frame.target_groups != 1 ||
            frame.chained_pairs + 1 != frame.draw_count) {
            result.outcome = "unsupported-capture";
            result.error =
                "frame sequence requires one target group with every consecutive "
                "draw chained";
            return result;
        }
    } else {
        for (const auto& draw : frame.draws) {
            if (draw.rtv_resource_id == 0) {
                result.outcome = "unsupported-capture";
                result.error =
                    "multi-group replay requires rtv_resource_id in every draw";
                return result;
            }
        }
    }
    const std::filesystem::path base(capture_dir);
    std::vector<std::pair<uint32_t, std::string>> entries;
    if (!ParseFrameEntries(base, &entries, &result.error)) {
        result.outcome = "unsupported-capture";
        return result;
    }
    if (frame.draws.size() != entries.size()) {
        result.outcome = "unsupported-capture";
        result.error = "draw manifest count does not match frame.txt";
        return result;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        if (frame.draws[i].ordinal != entries[i].first) {
            result.outcome = "unsupported-capture";
            result.error = "draw manifest order does not match frame.txt";
            return result;
        }
    }
    // The validator groups by stable resource ID when present, so a single
    // target group means every draw either has no resource ID or shares one.
    uint32_t sequence_resource_id = 0;
    for (const auto& draw : frame.draws) {
        if (draw.rtv_resource_id != 0) {
            sequence_resource_id = draw.rtv_resource_id;
            break;
        }
    }
    const uint32_t first_ordinal = entries.front().first;
    const uint32_t last_ordinal = entries.back().first;
    const std::vector<FrameEvent> events = LoadFrameEvents(base);
    for (const auto& event : events) {
        if (event.malformed) {
            result.outcome = "unsupported-event";
            result.error = "malformed frame event line";
            return result;
        }
    }
    std::vector<AppliedClear> applied_clears;
    for (const auto& event : events) {
        if (event.at_draw < first_ordinal || event.at_draw > last_ordinal) {
            continue;
        }
        if (event.at_draw == first_ordinal) {
            // Events at the first ordinal are already reflected in the first
            // draw's captured before image.
            if (event.type == FrameEventType::Clear) ++result.skipped_clears;
            continue;
        }
        const size_t index = event.at_draw - first_ordinal;
        if (index >= frame.draws.size()) {
            result.outcome = "unsupported-capture";
            result.error = "frame event at_draw=" +
                           std::to_string(event.at_draw) +
                           " is not a captured draw ordinal";
            return result;
        }
        const FrameDrawSummary& draw = frame.draws[index];
        if (event.type == FrameEventType::Clear) {
            if (draw.rtv_id == 0) {
                result.outcome = "unsupported-capture";
                result.error =
                    "clear events require rtv_id in every draw manifest";
                return result;
            }
            if (event.rtv_id != draw.rtv_id) {
                ++result.skipped_clears;
                continue;
            }
            if (draw.rtv_format != 28 || draw.samples != 1) {
                result.outcome = "unsupported-format";
                result.error =
                    "clear event at_draw=" + std::to_string(event.at_draw) +
                    " targets format " + std::to_string(draw.rtv_format) +
                    " samples " + std::to_string(draw.samples) +
                    "; only single-sample DXGI_FORMAT_R8G8B8A8_UNORM (28) is "
                    "supported";
                return result;
            }
            if (draw.width == 0 || draw.height == 0) {
                result.outcome = "unsupported-capture";
                result.error = "clear event target has zero extent";
                return result;
            }
            applied_clears.push_back(
                {event.at_draw,
                 {event.color[0], event.color[1], event.color[2], event.color[3]}});
            continue;
        }
        if (event.type == FrameEventType::CopyResource ||
            event.type == FrameEventType::CopySubresource ||
            event.type == FrameEventType::Resolve) {
            if (!event.has_ids) {
                result.outcome = "unsupported-capture";
                result.error =
                    std::string("frame event ") +
                    FrameEventTypeName(event.type) +
                    " at_draw=" + std::to_string(event.at_draw) +
                    " lacks dst_id/src_id";
                return result;
            }
            if (sequence_resource_id == 0) {
                result.outcome = "unsupported-capture";
                result.error =
                    "copy/resolve events require rtv_resource_id in every "
                    "draw manifest";
                return result;
            }
            if (event.dst_id == sequence_resource_id) {
                ++result.unhandled_events;
                result.outcome = "unsupported-event";
                result.error =
                    std::string("unhandled ") +
                    FrameEventTypeName(event.type) + " event at_draw=" +
                    std::to_string(event.at_draw) +
                    " writes the replayed resource " +
                    std::to_string(sequence_resource_id);
                return result;
            }
            // Copies/resolves that only read the replayed resource do not
            // change the target image and are left to the per-draw capture.
            continue;
        }
        result.outcome = "unsupported-event";
        result.error = "unknown frame event at_draw=" +
                       std::to_string(event.at_draw);
        return result;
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
    // Multi-group replay keeps an independent color/depth feed per target
    // resource; single-group replay uses the key 0 entry only.
    struct GroupFeed {
        std::vector<uint8_t> pixels;
        std::vector<uint8_t> depth;
    };
    std::unordered_map<uint32_t, GroupFeed> group_feeds;
    std::vector<uint8_t> final_pixels;
    struct ChainResult {
        std::vector<FrameSequenceDrawResult> draws;
        std::string outcome;
        std::string error;
        uint32_t applied_clears = 0;
        uint32_t matched_draws = 0;
        uint32_t validation_error_count = 0;
        bool validation_clean = true;
        std::vector<uint8_t> final_pixels;
    };
    const auto run_chain = [&](const std::vector<size_t>& indices,
                               int gpu) -> ChainResult {
        ChainResult chain;
        GroupFeed group_feed;
        for (const size_t i : indices) {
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
                chain.outcome = "unsupported-capture";
                chain.error = "frame capture exceeds the 1 GiB sequence cap";
                break;
            }
            std::filesystem::create_directories(target, ec);
            std::filesystem::copy(source, target,
                                  std::filesystem::copy_options::recursive |
                                      std::filesystem::copy_options::overwrite_existing,
                                  ec);
            if (ec) {
                chain.outcome = "setup-failed";
                chain.error = "could not copy draw " + std::to_string(entry.first);
                break;
            }
            if (!group_feed.pixels.empty()) {
                bool clear_applied = true;
                for (const auto& clear : applied_clears) {
                    if (clear.ordinal != entry.first) continue;
                    if (i >= frame.draws.size()) continue;
                    const FrameDrawSummary& draw = frame.draws[i];
                    const size_t expected =
                        static_cast<size_t>(draw.width) * draw.height * 4;
                    if (expected == 0 || group_feed.pixels.size() != expected) {
                        chain.outcome = "unsupported-capture";
                        chain.error =
                            "intermediate image size does not match the clear "
                            "target";
                        clear_applied = false;
                        break;
                    }
                    const auto to_byte = [](float value) {
                        value = std::clamp(value, 0.0f, 1.0f);
                        return static_cast<uint8_t>(value * 255.0f + 0.5f);
                    };
                    const uint8_t rgba[4] = {to_byte(clear.color[0]),
                                             to_byte(clear.color[1]),
                                             to_byte(clear.color[2]),
                                             to_byte(clear.color[3])};
                    for (size_t p = 0; p + 3 < group_feed.pixels.size(); p += 4) {
                        std::memcpy(group_feed.pixels.data() + p, rgba, sizeof(rgba));
                    }
                    ++chain.applied_clears;
                }
                if (!clear_applied) break;
                std::vector<uint8_t> feed = group_feed.pixels;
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
                    chain.outcome = "setup-failed";
                    chain.error = "could not write the intermediate before image";
                    break;
                }
            }
            bool depth_carried = false;
            uint64_t carried_depth_checksum = 0;
            const std::filesystem::path depth_target = target / "depth_before.bin";
            const bool target_uses_depth =
                i < frame.draws.size() ? frame.draws[i].depth != 0 : true;
            if (!group_feed.depth.empty() && target_uses_depth &&
                std::filesystem::exists(depth_target, ec)) {
                std::vector<uint8_t> captured_depth;
                if (!ReadBytes(depth_target, &captured_depth) ||
                    captured_depth.size() !=
                        static_cast<size_t>(group_feed.depth.size() / 4) * 8) {
                    chain.outcome = "unsupported-capture";
                    chain.error = "carried depth does not match the next draw's "
                                   "depth attachment";
                    break;
                }
                // Keep the captured stencil bytes and replace the depth word with
                // the previous draw's rendered depth.
                std::vector<uint8_t> expanded(captured_depth.size());
                for (size_t sample = 0; sample < group_feed.depth.size() / 4;
                     ++sample) {
                    std::memcpy(expanded.data() + sample * 8,
                                group_feed.depth.data() + sample * 4, 4);
                    std::memcpy(expanded.data() + sample * 8 + 4,
                                captured_depth.data() + sample * 8 + 4, 4);
                }
                if (!WriteBytes(depth_target, expanded)) {
                    chain.outcome = "setup-failed";
                    chain.error = "could not write the carried depth image";
                    break;
                }
                depth_carried = true;
                carried_depth_checksum = checksum::Fnv1a64(
                    group_feed.depth.data(), group_feed.depth.size());
            }
            const int draw_gpu = gpu;
            const auto replay_start = std::chrono::steady_clock::now();
            const CapturedDrawReplayResult replay = RunCapturedDrawReplay(
                target.string(), validation, false, false, false, draw_gpu,
                shader_dir, external_backend);
            const double replay_ms =
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - replay_start)
                    .count();
            FrameSequenceDrawResult draw;
            draw.ordinal = entry.first;
            draw.replay_ms = replay_ms;
            draw.gpu_index = draw_gpu;
            draw.vulkan_gpu = replay.vulkan_gpu;
            draw.depth_carried = depth_carried;
            draw.carried_depth_checksum = carried_depth_checksum;
            draw.rendered_depth_checksum =
                replay.rendered_depth.empty()
                    ? 0
                    : checksum::Fnv1a64(replay.rendered_depth.data(),
                                        replay.rendered_depth.size());
            draw.outcome = replay.outcome;
            draw.error = replay.error;
            draw.translator = replay.translator;
            draw.success = replay.success;
            draw.pixels_match = replay.pixels_match;
            draw.validation_clean = replay.validation_clean;
            draw.validation_error_count = replay.validation_error_count;
            chain.validation_clean = chain.validation_clean && replay.validation_clean;
            chain.validation_error_count += replay.validation_error_count;
            draw.max_delta = replay.max_delta;
            draw.mismatched_pixels = replay.mismatched_pixels;
            draw.rendered_checksum = replay.rendered_checksum;
            draw.reference_checksum = replay.reference_checksum;
            chain.draws.push_back(draw);
            // Track the last attempted draw's image separately from the chaining
            // feed. If this draw fails, an earlier draw's image must never be
            // exported as the final frame.
            chain.final_pixels = replay.rendered_pixels;
            if (!replay.success || replay.rendered_pixels.empty()) {
                chain.outcome = "replay-failed";
                chain.error = "draw " + std::to_string(entry.first) +
                               " did not produce a replay image: " + replay.error;
                break;
            }
            if (replay.pixels_match) ++chain.matched_draws;
            group_feed.pixels = replay.rendered_pixels;
            if (!replay.rendered_depth.empty()) {
                group_feed.depth = replay.rendered_depth;
            }
        }
        return chain;
    };
    const bool parallel_chains =
        multi_group && !gpu_assignment.empty() && entries.size() > 1;
    if (parallel_chains) {
        std::unordered_map<uint32_t, std::vector<size_t>> groups;
        for (size_t i = 0; i < entries.size(); ++i) {
            groups[frame.draws[i].rtv_resource_id].push_back(i);
        }
        struct PendingChain {
            uint32_t last_ordinal = 0;
            std::future<ChainResult> future;
        };
        std::vector<PendingChain> pending;
        uint32_t next_gpu = 0;
        for (auto& [key, indices] : groups) {
            (void)key;
            const int gpu = gpu_assignment[next_gpu++ % gpu_assignment.size()];
            PendingChain item;
            item.last_ordinal = entries[indices.back()].first;
            item.future = std::async(std::launch::async, [&, indices, gpu] {
                return run_chain(indices, gpu);
            });
            pending.push_back(std::move(item));
        }
        uint32_t last_chain_ordinal = 0;
        for (auto& item : pending) {
            ChainResult chain = item.future.get();
            result.applied_clears += chain.applied_clears;
            result.matched_draws += chain.matched_draws;
            result.validation_clean =
                result.validation_clean && chain.validation_clean;
            result.validation_error_count += chain.validation_error_count;
            for (auto& draw : chain.draws) result.draws.push_back(std::move(draw));
            if (!chain.outcome.empty() && result.outcome == "frame-sequence-replay") {
                result.outcome = chain.outcome;
                result.error = chain.error;
            }
            if (item.last_ordinal >= last_chain_ordinal) {
                last_chain_ordinal = item.last_ordinal;
                final_pixels = chain.final_pixels;
            }
        }
        std::sort(result.draws.begin(), result.draws.end(),
                  [](const FrameSequenceDrawResult& a,
                     const FrameSequenceDrawResult& b) {
                      return a.ordinal < b.ordinal;
                  });
    } else {
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        const uint32_t group_key =
            i < frame.draws.size() ? frame.draws[i].rtv_resource_id : 0;
        GroupFeed& group_feed = group_feeds[group_key];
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
        if (!group_feed.pixels.empty()) {
            bool clear_applied = true;
            for (const auto& clear : applied_clears) {
                if (clear.ordinal != entry.first) continue;
                if (i >= frame.draws.size()) continue;
                const FrameDrawSummary& draw = frame.draws[i];
                const size_t expected =
                    static_cast<size_t>(draw.width) * draw.height * 4;
                if (expected == 0 || group_feed.pixels.size() != expected) {
                    result.outcome = "unsupported-capture";
                    result.error =
                        "intermediate image size does not match the clear "
                        "target";
                    clear_applied = false;
                    break;
                }
                const auto to_byte = [](float value) {
                    value = std::clamp(value, 0.0f, 1.0f);
                    return static_cast<uint8_t>(value * 255.0f + 0.5f);
                };
                const uint8_t rgba[4] = {to_byte(clear.color[0]),
                                         to_byte(clear.color[1]),
                                         to_byte(clear.color[2]),
                                         to_byte(clear.color[3])};
                for (size_t p = 0; p + 3 < group_feed.pixels.size(); p += 4) {
                    std::memcpy(group_feed.pixels.data() + p, rgba, sizeof(rgba));
                }
                ++result.applied_clears;
            }
            if (!clear_applied) break;
            std::vector<uint8_t> feed = group_feed.pixels;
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
        bool depth_carried = false;
        uint64_t carried_depth_checksum = 0;
        const std::filesystem::path depth_target = target / "depth_before.bin";
        const bool target_uses_depth =
            i < frame.draws.size() ? frame.draws[i].depth != 0 : true;
        if (!group_feed.depth.empty() && target_uses_depth &&
            std::filesystem::exists(depth_target, ec)) {
            std::vector<uint8_t> captured_depth;
            if (!ReadBytes(depth_target, &captured_depth) ||
                captured_depth.size() !=
                    static_cast<size_t>(group_feed.depth.size() / 4) * 8) {
                result.outcome = "unsupported-capture";
                result.error = "carried depth does not match the next draw's "
                               "depth attachment";
                break;
            }
            // Keep the captured stencil bytes and replace the depth word with
            // the previous draw's rendered depth.
            std::vector<uint8_t> expanded(captured_depth.size());
            for (size_t sample = 0; sample < group_feed.depth.size() / 4;
                 ++sample) {
                std::memcpy(expanded.data() + sample * 8,
                            group_feed.depth.data() + sample * 4, 4);
                std::memcpy(expanded.data() + sample * 8 + 4,
                            captured_depth.data() + sample * 8 + 4, 4);
            }
            if (!WriteBytes(depth_target, expanded)) {
                result.outcome = "setup-failed";
                result.error = "could not write the carried depth image";
                break;
            }
            depth_carried = true;
            carried_depth_checksum = checksum::Fnv1a64(
                group_feed.depth.data(), group_feed.depth.size());
        }
        const int draw_gpu =
            gpu_assignment.empty()
                ? gpu_index
                : gpu_assignment[i % gpu_assignment.size()];
        const auto replay_start = std::chrono::steady_clock::now();
        const CapturedDrawReplayResult replay = RunCapturedDrawReplay(
            target.string(), validation, false, false, false, draw_gpu,
            shader_dir, external_backend);
        const double replay_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - replay_start)
                .count();
        FrameSequenceDrawResult draw;
        draw.ordinal = entry.first;
        draw.replay_ms = replay_ms;
        draw.gpu_index = draw_gpu;
        draw.vulkan_gpu = replay.vulkan_gpu;
        draw.depth_carried = depth_carried;
        draw.carried_depth_checksum = carried_depth_checksum;
        draw.rendered_depth_checksum =
            replay.rendered_depth.empty()
                ? 0
                : checksum::Fnv1a64(replay.rendered_depth.data(),
                                    replay.rendered_depth.size());
        draw.outcome = replay.outcome;
        draw.error = replay.error;
        draw.translator = replay.translator;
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
        // Track the last attempted draw's image separately from the chaining
        // feed. If this draw fails, an earlier draw's image must never be
        // exported as the final frame.
        final_pixels = replay.rendered_pixels;
        if (!replay.success || replay.rendered_pixels.empty()) {
            result.outcome = "replay-failed";
            result.error = "draw " + std::to_string(entry.first) +
                           " did not produce a replay image: " + replay.error;
            break;
        }
        if (replay.pixels_match) ++result.matched_draws;
        group_feed.pixels = replay.rendered_pixels;
        if (!replay.rendered_depth.empty()) {
            group_feed.depth = replay.rendered_depth;
        }
    }
    }
    if (!result.draws.empty()) {
        const FrameSequenceDrawResult& last = result.draws.back();
        result.final_match = last.pixels_match;
        result.final_max_delta = last.max_delta;
        result.final_mismatched_pixels = last.mismatched_pixels;
        result.final_rendered_checksum = last.rendered_checksum;
        result.final_reference_checksum = last.reference_checksum;
    }
    if (!image_path.empty()) {
        result.image_path = image_path;
        if (result.draws.size() != entries.size() || result.draws.empty()) {
            // An early setup/copy failure must not export an earlier draw's
            // image as if it were the final frame.
            result.image_error =
                "final draw was not replayed; no image exported";
        } else {
            result.image_width = frame.draws.back().width;
            result.image_height = frame.draws.back().height;
            if (final_pixels.empty()) {
                result.image_error = "final draw produced no replay image";
            } else {
                const uint64_t expected =
                    static_cast<uint64_t>(result.image_width) *
                    static_cast<uint64_t>(result.image_height) * 4ull;
                if (expected != final_pixels.size()) {
                    result.image_error =
                        "final image size does not match the last draw manifest";
                } else {
                    result.image_checksum = vultra::checksum::Fnv1a64(
                        final_pixels.data(), final_pixels.size());
                    std::string error;
                    if (WriteBmp32(vultra::platform::WideFromUtf8(image_path),
                                   result.image_width, result.image_height,
                                   final_pixels, &error)) {
                        result.image_exported = true;
                    } else {
                        result.image_error = error;
                    }
                }
            }
        }
    }
    // Every replayed draw must match, not only the final one.
    result.success = result.draws.size() == entries.size() &&
                     result.matched_draws == result.draw_count &&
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
    root.Set("external_backend", result.external_backend);
    root.Set("shader_dir", result.shader_dir);
    root.Set("perturbed_feed", result.perturbed_feed);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("draw_count", result.draw_count);
    root.Set("matched_draws", result.matched_draws);
    root.Set("applied_clears", result.applied_clears);
    root.Set("skipped_clears", result.skipped_clears);
    root.Set("unhandled_events", result.unhandled_events);
    root.Set("final_match", result.final_match);
    root.Set("final_max_delta", result.final_max_delta);
    root.Set("final_mismatched_pixels", result.final_mismatched_pixels);
    root.Set("final_rendered_checksum",
             json::HexU64(result.final_rendered_checksum));
    root.Set("final_reference_checksum",
             json::HexU64(result.final_reference_checksum));
    root.Set("image_exported", result.image_exported);
    root.Set("image_path", result.image_path);
    root.Set("image_error", result.image_error);
    root.Set("image_width", result.image_width);
    root.Set("image_height", result.image_height);
    root.Set("image_checksum", json::HexU64(result.image_checksum));
    root.Set("sequence_caveat",
             "uses the existing per-draw Vulkan replay paths; each later draw "
             "receives the previous rendered pixels as its before image; "
             "between-draw clears are applied from frame_events.txt when rtv_id "
             "matches and the target is single-sample R8G8B8A8_UNORM; "
             "copy/resolve events that write the replayed resource fail closed, "
             "read-only copies/resolves are left to the per-draw capture; the "
             "optional external backend translates captured DXBC from "
             "shader_dir and replays generic draws with captured depth, "
             "VS/PS constant buffers and texture slots; specialized captures "
             "still use their hand-written paths");
    json::Value draws = json::Value::Array{};
    for (const auto& draw : result.draws) {
        json::Value item = json::Value::Object{};
        item.Set("ordinal", draw.ordinal);
        item.Set("outcome", draw.outcome);
        item.Set("error", draw.error);
        item.Set("translator", draw.translator);
        item.Set("gpu_index", draw.gpu_index);
        item.Set("vulkan_gpu", draw.vulkan_gpu);
        item.Set("success", draw.success);
        item.Set("pixels_match", draw.pixels_match);
        item.Set("validation_clean", draw.validation_clean);
        item.Set("validation_error_count", draw.validation_error_count);
        item.Set("max_delta", draw.max_delta);
        item.Set("mismatched_pixels", draw.mismatched_pixels);
        item.Set("rendered_checksum", json::HexU64(draw.rendered_checksum));
        item.Set("reference_checksum", json::HexU64(draw.reference_checksum));
        item.Set("replay_ms", draw.replay_ms);
        item.Set("depth_carried", draw.depth_carried);
        item.Set("carried_depth_checksum",
                 json::HexU64(draw.carried_depth_checksum));
        item.Set("rendered_depth_checksum",
                 json::HexU64(draw.rendered_depth_checksum));
        draws.Push(std::move(item));
    }
    root.Set("draws", std::move(draws));
    return root;
}

} // namespace vultra::translate
