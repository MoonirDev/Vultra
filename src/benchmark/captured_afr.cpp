#include "vultra/benchmark/captured_afr.hpp"

#include "benchmark/common.hpp"
#include "vultra/core/checksum.hpp"
#include "vultra/vulkan/device.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace vultra::bench {
namespace {

struct FrameEntry {
    uint32_t index = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    uint64_t checksum = 0;
    std::string file;
};

bool ParseManifestLine(const std::string& line, FrameEntry* entry) {
    std::unordered_map<std::string, std::string> values;
    std::istringstream stream(line);
    std::string token;
    while (stream >> token) {
        const auto equals = token.find('=');
        if (equals == std::string::npos) continue;
        values[token.substr(0, equals)] = token.substr(equals + 1);
    }
    const auto frame = values.find("frame");
    const auto width = values.find("width");
    const auto height = values.find("height");
    const auto format = values.find("format");
    const auto checksum = values.find("checksum");
    const auto file = values.find("file");
    if (frame == values.end() || width == values.end() ||
        height == values.end() || format == values.end() ||
        checksum == values.end() || file == values.end()) {
        return false;
    }
    try {
        entry->index = static_cast<uint32_t>(std::stoul(frame->second));
        entry->width = static_cast<uint32_t>(std::stoul(width->second));
        entry->height = static_cast<uint32_t>(std::stoul(height->second));
        entry->format = static_cast<uint32_t>(std::stoul(format->second));
        entry->checksum = std::stoull(checksum->second, nullptr, 0);
        entry->file = file->second;
    } catch (...) {
        return false;
    }
    return entry->width > 0 && entry->height > 0;
}

std::string JoinU32(const std::vector<uint32_t>& values) {
    std::string text;
    for (const uint32_t value : values) {
        if (!text.empty()) text += ",";
        text += std::to_string(value);
    }
    return text;
}

std::string JoinBool(const std::vector<bool>& values) {
    std::string text;
    for (const bool value : values) {
        if (!text.empty()) text += ",";
        text += value ? "1" : "0";
    }
    return text;
}

std::string JoinHex(const std::vector<uint64_t>& values) {
    std::string text;
    for (const uint64_t value : values) {
        if (!text.empty()) text += ",";
        text += json::HexU64(value);
    }
    return text;
}

std::string JoinNames(const std::vector<std::string>& values) {
    std::string text;
    for (const auto& value : values) {
        if (!text.empty()) text += ",";
        text += value;
    }
    return text;
}

} // namespace

CapturedFrameSequence LoadCapturedFrameSequence(const std::string& directory,
                                                uint32_t max_frames,
                                                std::string* error) {
    CapturedFrameSequence sequence;
    sequence.capture_dir = directory;
    const auto fail = [&](const std::string& message) {
        // A failed load must never leak a partial sequence to callers; the
        // caller treats a non-empty frame list as a complete sequence.
        sequence.frames.clear();
        sequence.checksums.clear();
        if (error) *error = message;
        return sequence;
    };
    const std::filesystem::path root = std::filesystem::path(directory);
    std::ifstream manifest(root / "manifest.txt");
    if (!manifest) {
        return fail("frame capture manifest.txt is missing");
    }
    std::vector<FrameEntry> entries;
    std::string line;
    while (std::getline(manifest, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        FrameEntry entry;
        if (!ParseManifestLine(line, &entry)) {
            return fail("malformed frame capture manifest line");
        }
        entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(),
              [](const FrameEntry& a, const FrameEntry& b) {
                  return a.index < b.index;
              });
    if (entries.empty()) {
        return fail("frame capture manifest contains no frames");
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].index != i) {
            return fail("frame capture indices are not contiguous from zero");
        }
    }
    if (max_frames > 0 && entries.size() > max_frames) {
        entries.resize(max_frames);
    }
    sequence.width = entries.front().width;
    sequence.height = entries.front().height;
    sequence.dxgi_format = entries.front().format;
    const bool bgra = sequence.dxgi_format == 87;
    if (!bgra && sequence.dxgi_format != 28) {
        return fail("unsupported captured frame format");
    }
    const size_t expected = static_cast<size_t>(sequence.width) * sequence.height * 4;
    for (const auto& entry : entries) {
        if (entry.width != sequence.width || entry.height != sequence.height ||
            entry.format != sequence.dxgi_format) {
            return fail("captured frames have inconsistent dimensions or formats");
        }
        const std::filesystem::path relative(entry.file);
        char expected_name[32] = {};
        std::snprintf(expected_name, sizeof(expected_name), "frame_%04u.bin",
                      entry.index);
        if (relative.has_parent_path() || entry.file.empty() ||
            entry.file != expected_name) {
            return fail("captured frame file name does not match its index");
        }
        std::ifstream input(root / relative, std::ios::binary);
        if (!input) {
            return fail("captured frame file is missing: " + entry.file);
        }
        input.seekg(0, std::ios::end);
        const auto file_size = input.tellg();
        input.seekg(0, std::ios::beg);
        if (file_size < 0 || static_cast<size_t>(file_size) != expected) {
            return fail("captured frame size does not match the manifest: " +
                        entry.file);
        }
        std::vector<uint8_t> bytes(expected);
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        if (!input || static_cast<size_t>(input.gcount()) != expected) {
            return fail("captured frame is truncated: " + entry.file);
        }
        const uint64_t native_checksum =
            checksum::Fnv1a64(bytes.data(), bytes.size());
        if (entry.checksum == 0) {
            return fail("captured frame manifest is missing a checksum: " +
                        entry.file);
        }
        if (native_checksum != entry.checksum) {
            return fail("captured frame checksum mismatch: " + entry.file);
        }
        if (bgra) {
            for (size_t i = 0; i + 3 < bytes.size(); i += 4) {
                std::swap(bytes[i], bytes[i + 2]);
            }
        }
        std::vector<uint32_t> pixels(static_cast<size_t>(sequence.width) *
                                     sequence.height);
        std::memcpy(pixels.data(), bytes.data(), bytes.size());
        sequence.frames.push_back(std::move(pixels));
        // Report the native-format checksum so it matches the capture manifest;
        // BGRA frames are converted to RGBA for presentation only.
        sequence.checksums.push_back(native_checksum);
    }
    return sequence;
}

CapturedFrameTemporalMetrics AnalyzeCapturedFrames(
    const std::vector<std::vector<uint32_t>>& frames,
    uint32_t max_changed_percent, uint32_t max_delta_threshold) {
    CapturedFrameTemporalMetrics metrics;
    if (frames.size() < 2) {
        metrics.reason = "single frame or empty sequence";
        return metrics;
    }
    uint64_t total_delta = 0;
    uint64_t total_channels = 0;
    for (size_t i = 1; i < frames.size(); ++i) {
        const auto& previous = frames[i - 1];
        const auto& current = frames[i];
        if (previous.size() != current.size() || previous.empty()) {
            metrics.compatible = false;
            metrics.reason = "frame size mismatch";
            return metrics;
        }
        const auto* a = reinterpret_cast<const uint8_t*>(previous.data());
        const auto* b = reinterpret_cast<const uint8_t*>(current.data());
        uint64_t changed = 0;
        for (size_t pixel = 0; pixel < previous.size(); ++pixel) {
            uint32_t max_channel = 0;
            for (size_t channel = 0; channel < 4; ++channel) {
                const uint32_t av = a[pixel * 4 + channel];
                const uint32_t bv = b[pixel * 4 + channel];
                const uint32_t delta = av > bv ? av - bv : bv - av;
                if (delta > max_channel) max_channel = delta;
                total_delta += delta;
                ++total_channels;
            }
            if (max_channel != 0) ++changed;
            if (max_channel > metrics.max_delta) {
                metrics.max_delta = static_cast<uint32_t>(max_channel);
            }
        }
        if (changed > metrics.max_changed_pixels) {
            metrics.max_changed_pixels = static_cast<uint32_t>(changed);
        }
        const double fraction =
            static_cast<double>(changed) / static_cast<double>(previous.size());
        if (fraction > metrics.max_changed_fraction) {
            metrics.max_changed_fraction = fraction;
        }
    }
    metrics.mean_delta = total_channels == 0
                             ? 0.0
                             : static_cast<double>(total_delta) /
                                   static_cast<double>(total_channels);
    const double allowed_fraction =
        static_cast<double>(max_changed_percent) / 100.0;
    metrics.compatible = metrics.max_changed_fraction <= allowed_fraction &&
                         metrics.max_delta <= max_delta_threshold;
    if (!metrics.compatible) {
        metrics.reason = "inter-frame change exceeds the temporal threshold";
    } else {
        metrics.reason = "inter-frame change within the temporal threshold";
    }
    return metrics;
}

namespace {

struct DeviceContext {
    std::unique_ptr<vk::Device> device;
    vk::ImageAllocation image;
    vk::BufferAllocation upload;
    vk::BufferAllocation readback;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    uint32_t gpu_index = 0;
    std::string name;
};

bool ExecuteRoundTrip(DeviceContext* context, const std::vector<uint32_t>& pixels,
                      std::string* error) {
    const size_t bytes = pixels.size() * sizeof(uint32_t);
    if (context == nullptr || !context->device) {
        if (error) *error = "GPU context is null";
        return false;
    }
    if (context->upload.size < bytes || context->readback.size < bytes) {
        if (error) *error = "GPU round-trip buffers are too small";
        return false;
    }
    std::memcpy(context->upload.mapped, pixels.data(), bytes);
    const auto& fn = context->device->fn();
    const VkDevice handle = context->device->handle();
    fn.vkResetFences(handle, 1, &context->fence);
    fn.vkResetCommandBuffer(context->command, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(context->command, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = context->image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(context->command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {static_cast<uint32_t>(context->image.width),
                        static_cast<uint32_t>(context->image.height), 1};
    fn.vkCmdCopyBufferToImage(context->command, context->upload.buffer,
                              context->image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(context->command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    fn.vkCmdCopyImageToBuffer(context->command, context->image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              context->readback.buffer, 1, &copy);
    fn.vkEndCommandBuffer(context->command);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &context->command;
    if (fn.vkQueueSubmit(context->device->queue(), 1, &submit, context->fence) !=
            VK_SUCCESS ||
        fn.vkWaitForFences(handle, 1, &context->fence, VK_TRUE, UINT64_MAX) !=
            VK_SUCCESS) {
        if (error) *error = "GPU round-trip submit/wait failed";
        return false;
    }
    return std::memcmp(context->readback.mapped, pixels.data(), bytes) == 0;
}

void DestroyContext(DeviceContext* context) {
    if (context == nullptr || !context->device) return;
    const auto& fn = context->device->fn();
    const VkDevice handle = context->device->handle();
    fn.vkDeviceWaitIdle(handle);
    if (context->fence != VK_NULL_HANDLE) {
        fn.vkDestroyFence(handle, context->fence, nullptr);
        context->fence = VK_NULL_HANDLE;
    }
    if (context->command != VK_NULL_HANDLE) {
        context->device->FreeCommandBuffer(context->command);
        context->command = VK_NULL_HANDLE;
    }
    context->device->DestroyImage(context->image);
    context->device->DestroyBuffer(context->upload);
    context->device->DestroyBuffer(context->readback);
}

bool CreateContext(vk::Loader& loader, const gpu::GpuInfo& gpu, uint32_t width,
                   uint32_t height, bool validation, DeviceContext* context,
                   std::string* error) {
    context->device = vk::Device::Create(loader, gpu, validation, error);
    if (!context->device) return false;
    context->gpu_index = gpu.index;
    context->name = gpu.name;
    context->image = context->device->CreateImage2D(
        width, height, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, error);
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4;
    context->upload = context->device->CreateBuffer(
        bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        error, true);
    context->readback = context->device->CreateBuffer(
        bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        error, true);
    context->command = context->device->AllocateCommandBuffer(error);
    context->fence = context->device->CreateFence(false, error);
    if (!context->image.image || !context->upload.buffer ||
        !context->readback.buffer || context->command == VK_NULL_HANDLE ||
        context->fence == VK_NULL_HANDLE) {
        if (error && error->empty()) *error = "GPU round-trip resource creation failed";
        DestroyContext(context);
        return false;
    }
    return true;
}

} // namespace

CapturedAfrResult RunCapturedAfr(vk::Loader& loader,
                                 const std::vector<gpu::GpuInfo>& gpus,
                                 const std::string& capture_dir,
                                 const CapturedAfrOptions& options) {
    CapturedAfrResult result;
    result.temporal_compatible = false;
    std::string error;
    result.sequence = LoadCapturedFrameSequence(capture_dir, 0, &error);
    if (result.sequence.frames.empty()) {
        result.error = error.empty() ? "captured frame sequence is empty" : error;
        return result;
    }
    result.temporal = AnalyzeCapturedFrames(
        result.sequence.frames, options.max_changed_percent,
        options.max_delta_threshold);
    result.temporal_compatible = result.temporal.compatible;
    if (options.force_temporal_fallback) {
        result.temporal_compatible = false;
        result.temporal.reason = "forced temporal fallback";
    }

    std::vector<gpu::GpuInfo> selected;
    for (const auto& gpu : gpus) {
        if (!gpu.usable_for_benchmark()) continue;
        if (!options.gpu_indices.empty() &&
            std::find(options.gpu_indices.begin(), options.gpu_indices.end(),
                      gpu.index) == options.gpu_indices.end()) {
            continue;
        }
        selected.push_back(gpu);
    }
    if (selected.empty()) {
        result.error = "no usable GPU for captured-frame AFR";
        return result;
    }
    SortGpusForBenchmark(selected);
    std::vector<DeviceContext> contexts;
    for (const auto& gpu : selected) {
        DeviceContext context;
        if (!CreateContext(loader, gpu, result.sequence.width,
                           result.sequence.height, options.validation, &context,
                           &error)) {
            if (contexts.empty()) {
                result.error = "primary GPU round-trip setup failed: " + error;
                return result;
            }
            continue;
        }
        result.gpu_indices.push_back(context.gpu_index);
        result.gpu_names.push_back(context.name);
        contexts.push_back(std::move(context));
    }
    if (contexts.empty()) {
        result.error = "no GPU round-trip context could be created";
        return result;
    }
    const bool too_few_frames = result.sequence.frames.size() < 2;
    if (!result.temporal_compatible || contexts.size() < 2 || too_few_frames) {
        result.single_gpu_fallback = true;
        if (too_few_frames) {
            result.fallback_reason = "fewer than two frames";
        } else if (!result.temporal_compatible) {
            result.fallback_reason = result.temporal.reason;
        } else {
            result.fallback_reason = "fewer than two usable GPUs";
        }
    }

    if (options.force_secondary_roundtrip_failure &&
        (!result.temporal_compatible || too_few_frames || contexts.size() < 2)) {
        result.error =
            "forced GPU fallback requires a compatible sequence, at least two "
            "frames and two GPUs";
        for (auto& context : contexts) DestroyContext(&context);
        return result;
    }
    const uint32_t gpu_count =
        (!result.temporal_compatible || too_few_frames)
            ? 1u
            : static_cast<uint32_t>(contexts.size());
    for (uint32_t frame = 0; frame < result.sequence.frames.size(); ++frame) {
        const uint32_t slot = frame % gpu_count;
        bool fell_back = false;
        bool ok = true;
        if (options.force_secondary_roundtrip_failure && slot != 0) {
            ok = false;
            error = "forced secondary GPU round-trip failure";
        } else {
            ok = ExecuteRoundTrip(&contexts[slot], result.sequence.frames[frame],
                                  &error);
        }
        if (!ok && slot != 0) {
            ok = ExecuteRoundTrip(&contexts[0], result.sequence.frames[frame],
                                  &error);
            fell_back = true;
        }
        if (!ok) {
            result.error = "captured frame " + std::to_string(frame) +
                           " round-trip failed: " + error;
            for (auto& context : contexts) DestroyContext(&context);
            return result;
        }
        if (fell_back) ++result.fallback_frames;
        result.assigned_gpu_indices.push_back(result.gpu_indices[slot]);
        result.effective_gpu_indices.push_back(
            fell_back ? result.gpu_indices[0] : result.gpu_indices[slot]);
        result.fallback.push_back(fell_back);
        // Native-format manifest checksum, not the converted RGBA bytes.
        result.frame_checksums.push_back(result.sequence.checksums[frame]);
    }
    for (auto& context : contexts) DestroyContext(&context);
    result.success = true;
    return result;
}

json::Value CapturedAfrToJson(const CapturedAfrResult& result,
                              const std::string& build,
                              const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_captured_afr");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("error", result.error);
    root.Set("capture_dir", result.sequence.capture_dir);
    root.Set("width", result.sequence.width);
    root.Set("height", result.sequence.height);
    root.Set("dxgi_format", result.sequence.dxgi_format);
    root.Set("frame_count", static_cast<uint32_t>(result.sequence.frames.size()));
    root.Set("temporal_compatible", result.temporal_compatible);
    root.Set("temporal_reason", result.temporal.reason);
    root.Set("max_changed_pixels", result.temporal.max_changed_pixels);
    root.Set("max_changed_fraction", result.temporal.max_changed_fraction);
    root.Set("max_delta", result.temporal.max_delta);
    root.Set("mean_delta", result.temporal.mean_delta);
    root.Set("single_gpu_fallback", result.single_gpu_fallback);
    root.Set("fallback_reason", result.fallback_reason);
    root.Set("fallback_frames", result.fallback_frames);
    root.Set("gpus", JoinNames(result.gpu_names));
    root.Set("assigned_gpu", JoinU32(result.assigned_gpu_indices));
    root.Set("effective_gpu", JoinU32(result.effective_gpu_indices));
    root.Set("frame_fallback", JoinBool(result.fallback));
    root.Set("frame_checksums", JoinHex(result.frame_checksums));
    return root;
}

} // namespace vultra::bench
