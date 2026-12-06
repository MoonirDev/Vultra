#include "vultra/benchmark/host_bridge.hpp"

#include "benchmark/common.hpp"
#include "vultra/benchmark/report.hpp"
#include "vultra/vulkan/device.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

namespace vultra::bench {
namespace {

constexpr VkDeviceSize kTransferBytes = 4ull * 1024ull * 1024ull;

std::vector<uint8_t> MakePattern(VkDeviceSize bytes) {
    std::vector<uint8_t> pattern(static_cast<size_t>(bytes));
    for (size_t i = 0; i < pattern.size(); ++i) {
        pattern[i] = static_cast<uint8_t>((i * 31u + (i >> 8) * 17u + 7u) & 0xFFu);
    }
    return pattern;
}

bool CopyBuffer(vk::Device& device, VkBuffer source, VkBuffer destination, VkDeviceSize size,
                std::string* error) {
    VkCommandBuffer command = device.AllocateCommandBuffer(error);
    if (command == VK_NULL_HANDLE) return false;

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (device.fn().vkBeginCommandBuffer(command, &begin) != VK_SUCCESS) {
        if (error) *error = "vkBeginCommandBuffer failed";
        device.FreeCommandBuffer(command);
        return false;
    }
    VkBufferCopy region{};
    region.size = size;
    device.fn().vkCmdCopyBuffer(command, source, destination, 1, &region);
    if (device.fn().vkEndCommandBuffer(command) != VK_SUCCESS) {
        if (error) *error = "vkEndCommandBuffer failed";
        device.FreeCommandBuffer(command);
        return false;
    }

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    if (device.fn().vkQueueSubmit(device.queue(), 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS) {
        if (error) *error = "vkQueueSubmit failed";
        device.FreeCommandBuffer(command);
        return false;
    }
    device.WaitIdle();
    device.FreeCommandBuffer(command);
    return true;
}

bool ContentMatches(const void* data, const std::vector<uint8_t>& pattern) {
    return data && std::memcmp(data, pattern.data(), pattern.size()) == 0;
}

bool SamePhysicalDevice(const gpu::GpuInfo& left, const gpu::GpuInfo& right) {
    if (left.physical_device == right.physical_device) return true;
    if (left.has_device_uuid && right.has_device_uuid && left.device_uuid == right.device_uuid) return true;
    if (left.has_device_luid && right.has_device_luid && left.device_luid == right.device_luid) return true;
    return false;
}

double MebibytesPerSecond(uint64_t bytes, double ms) {
    if (ms <= 0.0) return 0.0;
    return static_cast<double>(bytes) / (ms / 1000.0) / (1024.0 * 1024.0);
}

} // namespace

HostBridgeResult RunHostBridgeBenchmark(vk::Loader& loader, vk::Instance& instance,
                                        const std::vector<gpu::GpuInfo>& gpus,
                                        const std::vector<uint32_t>& gpu_indices, uint32_t iterations) {
    HostBridgeResult result;
    result.bytes = kTransferBytes;
    result.iterations = iterations == 0 ? 1 : iterations;
    result.validation_enabled = instance.validation_enabled();

    std::vector<gpu::GpuInfo> selected;
    if (gpu_indices.empty()) {
        for (const auto& gpu : gpus) {
            if (gpu.usable_for_benchmark()) selected.push_back(gpu);
        }
        SortGpusForBenchmark(selected);
        if (selected.size() > 2) selected.resize(2);
    } else {
        for (const uint32_t index : gpu_indices) {
            const auto it = std::find_if(gpus.begin(), gpus.end(),
                                         [&](const gpu::GpuInfo& gpu) { return gpu.index == index; });
            if (it == gpus.end() || !it->usable_for_benchmark()) {
                result.outcome = "unsupported";
                result.error = "requested GPU index " + std::to_string(index) + " is not usable";
                return result;
            }
            selected.push_back(*it);
        }
    }
    if (selected.size() != 2 || selected[0].index == selected[1].index ||
        SamePhysicalDevice(selected[0], selected[1])) {
        result.outcome = "unsupported";
        result.error = "host bridge requires two distinct usable GPUs";
        return result;
    }

    result.attempted = true;
    result.source_index = selected[0].index;
    result.destination_index = selected[1].index;
    result.source_name = selected[0].name;
    result.destination_name = selected[1].name;
    result.source_uuid = selected[0].UuidString();
    result.destination_uuid = selected[1].UuidString();
    result.source_driver = selected[0].DriverVersionString();
    result.destination_driver = selected[1].DriverVersionString();

    std::string error;
    auto source = vk::Device::Create(loader, selected[0], false, &error);
    if (!source) {
        result.outcome = "setup-failed";
        result.error = "source device creation failed: " + error;
        return result;
    }
    auto destination = vk::Device::Create(loader, selected[1], false, &error);
    if (!destination) {
        result.outcome = "setup-failed";
        result.error = "destination device creation failed: " + error;
        return result;
    }

    vk::BufferAllocation source_buffer;
    vk::BufferAllocation destination_buffer;
    vk::BufferAllocation source_staging;
    vk::BufferAllocation destination_staging;

    const auto cleanup = [&] {
        source->WaitIdle();
        destination->WaitIdle();
        if (destination_staging.buffer != VK_NULL_HANDLE) {
            destination->DestroyBuffer(destination_staging);
        }
        if (source_staging.buffer != VK_NULL_HANDLE) source->DestroyBuffer(source_staging);
        if (destination_buffer.buffer != VK_NULL_HANDLE) destination->DestroyBuffer(destination_buffer);
        if (source_buffer.buffer != VK_NULL_HANDLE) source->DestroyBuffer(source_buffer);
    };

    source_buffer = source->CreateBuffer(kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
    source_staging = source->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    destination_staging = destination->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    destination_buffer = destination->CreateBuffer(
        kTransferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);

    if (source_buffer.buffer == VK_NULL_HANDLE || source_staging.buffer == VK_NULL_HANDLE ||
        destination_staging.buffer == VK_NULL_HANDLE || destination_buffer.buffer == VK_NULL_HANDLE ||
        source_staging.mapped == nullptr || destination_staging.mapped == nullptr) {
        result.outcome = "setup-failed";
        result.error = "buffer allocation failed: " + error;
        cleanup();
        return result;
    }

    const std::vector<uint8_t> pattern = MakePattern(kTransferBytes);
    std::memcpy(source_staging.mapped, pattern.data(), pattern.size());
    if (!CopyBuffer(*source, source_staging.buffer, source_buffer.buffer, kTransferBytes, &error)) {
        result.outcome = "setup-failed";
        result.error = "source upload failed: " + error;
        cleanup();
        return result;
    }
    result.setup_complete = true;

    std::vector<uint8_t> host(kTransferBytes);
    std::vector<double> readback_times;
    std::vector<double> upload_times;
    std::vector<double> host_copy_times;
    std::vector<double> total_times;
    readback_times.reserve(result.iterations);
    upload_times.reserve(result.iterations);
    host_copy_times.reserve(result.iterations);
    total_times.reserve(result.iterations);

    // One uncounted warm-up transfer primes the copy engines and host caches.
    // Without it the first iteration is dominated by first-submit latency.
    result.warmup_iterations = 1;
    auto transfer_once = [&](double* readback_ms, double* host_copy_ms, double* upload_ms,
                             double* total_ms) -> bool {
        const double total_start = NowMs();
        const double readback_start = NowMs();
        if (!CopyBuffer(*source, source_buffer.buffer, source_staging.buffer, kTransferBytes, &error)) {
            result.error = "source readback failed: " + error;
            return false;
        }
        const double readback_end = NowMs();

        const double host_start = readback_end;
        std::memcpy(host.data(), source_staging.mapped, host.size());
        std::memcpy(destination_staging.mapped, host.data(), host.size());
        const double host_end = NowMs();

        if (!CopyBuffer(*destination, destination_staging.buffer, destination_buffer.buffer, kTransferBytes,
                        &error)) {
            result.error = "destination upload failed: " + error;
            return false;
        }
        const double upload_end = NowMs();

        *readback_ms = readback_end - readback_start;
        *host_copy_ms = host_end - host_start;
        *upload_ms = upload_end - host_end;
        *total_ms = upload_end - total_start;
        return true;
    };

    bool ok = true;
    double warm_readback = 0.0;
    double warm_host = 0.0;
    double warm_upload = 0.0;
    double warm_total = 0.0;
    if (!transfer_once(&warm_readback, &warm_host, &warm_upload, &warm_total)) {
        result.outcome = "failed";
        cleanup();
        return result;
    }

    for (uint32_t i = 0; i < result.iterations; ++i) {
        double readback_ms = 0.0;
        double host_copy_ms = 0.0;
        double upload_ms = 0.0;
        double total_ms = 0.0;
        if (!transfer_once(&readback_ms, &host_copy_ms, &upload_ms, &total_ms)) {
            ok = false;
            break;
        }
        readback_times.push_back(readback_ms);
        host_copy_times.push_back(host_copy_ms);
        upload_times.push_back(upload_ms);
        total_times.push_back(total_ms);
    }

    if (ok && total_times.size() == result.iterations) {
        if (!CopyBuffer(*destination, destination_buffer.buffer, destination_staging.buffer, kTransferBytes,
                        &error)) {
            result.error = "verification readback failed: " + error;
            ok = false;
        } else {
            result.content_match = ContentMatches(destination_staging.mapped, pattern);
            if (!result.content_match) {
                result.error = "destination content does not match the source pattern";
                ok = false;
            }
        }
    }

    result.completed_iterations = static_cast<uint32_t>(total_times.size());
    if (!readback_times.empty()) {
        result.readback_median_ms = Median(readback_times);
        result.upload_median_ms = Median(upload_times);
        result.host_copy_median_ms = Median(host_copy_times);
        result.total_median_ms = Median(total_times);
        result.readback_mib_per_s = MebibytesPerSecond(kTransferBytes, result.readback_median_ms);
        result.upload_mib_per_s = MebibytesPerSecond(kTransferBytes, result.upload_median_ms);
        result.host_copy_mib_per_s = MebibytesPerSecond(kTransferBytes, result.host_copy_median_ms);
        result.mib_per_s = MebibytesPerSecond(kTransferBytes, result.total_median_ms);
    }
    result.success = ok && result.content_match;
    result.outcome = result.success ? "host-staged-validated" : "failed";
    cleanup();
    return result;
}

json::Value HostBridgeToJson(const HostBridgeResult& result, const std::string& build,
                             const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_bridge_host");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("attempted", result.attempted);
    root.Set("setup_complete", result.setup_complete);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("source_index", result.source_index);
    root.Set("source_name", result.source_name);
    root.Set("source_uuid", result.source_uuid);
    root.Set("source_driver", result.source_driver);
    root.Set("destination_index", result.destination_index);
    root.Set("destination_name", result.destination_name);
    root.Set("destination_uuid", result.destination_uuid);
    root.Set("destination_driver", result.destination_driver);
    root.Set("mechanism", result.attempted ? "host-staged" : "none");
    root.Set("pair_kind", result.attempted ? "cross-physical-device" : "none");
    root.Set("iterations", result.iterations);
    root.Set("completed_iterations", result.completed_iterations);
    root.Set("warmup_iterations", result.warmup_iterations);
    root.Set("bytes", static_cast<double>(result.bytes));
    root.Set("validation_enabled", result.validation_enabled);
    root.Set("readback_median_ms", result.readback_median_ms);
    root.Set("upload_median_ms", result.upload_median_ms);
    root.Set("host_copy_median_ms", result.host_copy_median_ms);
    root.Set("total_median_ms", result.total_median_ms);
    root.Set("readback_mib_per_s", result.readback_mib_per_s);
    root.Set("upload_mib_per_s", result.upload_mib_per_s);
    root.Set("host_copy_mib_per_s", result.host_copy_mib_per_s);
    root.Set("mib_per_s", result.mib_per_s);
    root.Set("content_match", result.content_match);
    root.Set("error", result.error);
    root.Set("note",
             "Vendor-independent host-staged transfer: source GPU readback, host copy, destination GPU upload. "
             "This is the validated cross-device fallback, not a peer-to-peer transfer.");
    return root;
}

} // namespace vultra::bench
