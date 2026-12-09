#include "benchmark/internal.hpp"
#include "benchmark/common.hpp"
#include "vultra/core/checksum.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra_shaders_embedded.hpp"

#include <memory>
#include <vector>

namespace vultra::bench {
namespace {

struct ComputePushConstants {
    uint32_t width;
    uint32_t height;
    uint32_t row_offset;
    uint32_t passes;
    uint32_t seed;
};
static_assert(sizeof(ComputePushConstants) == 20, "compute push constant layout must match GLSL");

class ComputeWorker {
public:
    static std::unique_ptr<ComputeWorker> Create(vk::Loader& loader, const gpu::GpuInfo& info, uint32_t width,
                                                 std::string* error) {
        auto worker = std::unique_ptr<ComputeWorker>(new ComputeWorker());
        worker->info_ = info;
        worker->width_ = width;
        worker->device_ = vk::Device::Create(loader, info, false, error);
        if (!worker->device_) return nullptr;
        if (!worker->CreatePipeline(error)) return nullptr;
        return worker;
    }

    ~ComputeWorker() {
        if (!device_) return;
        const auto& fn = device_->fn();
        fn.vkDeviceWaitIdle(device_->handle());
        if (query_pool_ != VK_NULL_HANDLE) fn.vkDestroyQueryPool(device_->handle(), query_pool_, nullptr);
        if (fence_ != VK_NULL_HANDLE) fn.vkDestroyFence(device_->handle(), fence_, nullptr);
        if (command_buffer_ != VK_NULL_HANDLE) device_->FreeComputeCommandBuffer(command_buffer_);
        if (descriptor_pool_ != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(device_->handle(), descriptor_pool_, nullptr);
        }
        if (pipeline_ != VK_NULL_HANDLE) fn.vkDestroyPipeline(device_->handle(), pipeline_, nullptr);
        if (pipeline_layout_ != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(device_->handle(), pipeline_layout_, nullptr);
        }
        if (descriptor_layout_ != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(device_->handle(), descriptor_layout_, nullptr);
        }
        if (shader_ != VK_NULL_HANDLE) fn.vkDestroyShaderModule(device_->handle(), shader_, nullptr);
        device_->DestroyBuffer(output_);
        device_->DestroyBuffer(staging_);
        device_.reset(); // waits idle and destroys the device
    }

    bool AllocateTile(uint32_t rows, uint32_t row_offset, std::string* error) {
        if (rows == 0) {
            if (error) *error = "compute tile must have at least one row";
            return false;
        }
        device_->DestroyBuffer(output_);
        device_->DestroyBuffer(staging_);
        rows_ = rows;
        row_offset_ = row_offset;
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(width_) * rows * sizeof(uint32_t);
        output_ = device_->CreateBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, error, false);
        if (!output_.buffer) return false;
        staging_ = device_->CreateBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                         error, true);
        if (!staging_.buffer) return false;

        VkDescriptorBufferInfo buffer_info{};
        buffer_info.buffer = output_.buffer;
        buffer_info.offset = 0;
        buffer_info.range = VK_WHOLE_SIZE;
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = descriptor_set_;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &buffer_info;
        device_->fn().vkUpdateDescriptorSets(device_->handle(), 1, &write, 0, nullptr);
        return true;
    }

    bool Record(uint32_t passes, uint32_t seed, std::string* error) {
        const auto& fn = device_->fn();
        if (!fn.vkCmdResetQueryPool || !fn.vkCmdWriteTimestamp) {
            if (error) *error = "Vulkan timestamp/query reset entry points are unavailable";
            return false;
        }
        VkResult vk = fn.vkResetCommandBuffer(command_buffer_, 0);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkResetCommandBuffer failed";
            return false;
        }
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk = fn.vkBeginCommandBuffer(command_buffer_, &begin);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkBeginCommandBuffer failed";
            return false;
        }

        fn.vkCmdResetQueryPool(command_buffer_, query_pool_, 0, 3);
        fn.vkCmdWriteTimestamp(command_buffer_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, query_pool_, 0);
        fn.vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
        fn.vkCmdBindDescriptorSets(command_buffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout_, 0, 1,
                                   &descriptor_set_, 0, nullptr);
        ComputePushConstants push{width_, rows_, row_offset_, passes, seed};
        fn.vkCmdPushConstants(command_buffer_, pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        const uint32_t groups_x = (width_ + 7) / 8;
        const uint32_t groups_y = (rows_ + 7) / 8;
        fn.vkCmdDispatch(command_buffer_, groups_x, groups_y, 1);

        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = output_.buffer;
        barrier.offset = 0;
        barrier.size = VK_WHOLE_SIZE;
        fn.vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                0, nullptr, 1, &barrier, 0, nullptr);
        fn.vkCmdWriteTimestamp(command_buffer_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool_, 1);

        VkBufferCopy copy{};
        copy.srcOffset = 0;
        copy.dstOffset = 0;
        copy.size = staging_.size;
        fn.vkCmdCopyBuffer(command_buffer_, output_.buffer, staging_.buffer, 1, &copy);
        fn.vkCmdWriteTimestamp(command_buffer_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool_, 2);

        vk = fn.vkEndCommandBuffer(command_buffer_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkEndCommandBuffer failed";
            return false;
        }
        return true;
    }

    bool Submit(std::string* error) {
        const auto& fn = device_->fn();
        fn.vkResetFences(device_->handle(), 1, &fence_);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command_buffer_;
        const VkResult vk = fn.vkQueueSubmit(device_->compute_queue(), 1, &submit, fence_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkQueueSubmit failed (VkResult " + std::to_string(static_cast<int>(vk)) + ")";
            return false;
        }
        return true;
    }

    bool Wait(std::string* error) {
        const VkResult vk = device_->fn().vkWaitForFences(device_->handle(), 1, &fence_, VK_TRUE, UINT64_MAX);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkWaitForFences failed (VkResult " + std::to_string(static_cast<int>(vk)) + ")";
            return false;
        }
        return true;
    }

    bool Collect(TimestampCapture* capture, std::string* error) {
        return ReadTimestamps(*device_, query_pool_, capture, error);
    }

    uint64_t Checksum() const {
        return checksum::Fnv1a64(staging_.mapped, static_cast<size_t>(width_) * rows_ * sizeof(uint32_t));
    }

    void ComposeInto(uint32_t* destination, uint32_t destination_stride_pixels) const {
        const auto* source = static_cast<const uint8_t*>(staging_.mapped);
        auto* dest = reinterpret_cast<uint8_t*>(destination);
        const size_t row_bytes = static_cast<size_t>(width_) * sizeof(uint32_t);
        for (uint32_t y = 0; y < rows_; ++y) {
            std::memcpy(dest + (static_cast<size_t>(row_offset_ + y) * destination_stride_pixels * sizeof(uint32_t)),
                        source + static_cast<size_t>(y) * row_bytes, row_bytes);
        }
    }

    uint32_t rows() const { return rows_; }
    uint32_t row_offset() const { return row_offset_; }
    const gpu::GpuInfo& info() const { return info_; }
    vk::Device& device() { return *device_; }

private:
    ComputeWorker() = default;

    bool CreatePipeline(std::string* error) {
        auto& fn = device_->fn();
        if (!fn.vkCmdResetQueryPool || !fn.vkCmdWriteTimestamp) {
            if (error) *error = "GPU/driver lacks Vulkan 1.2 timestamp query support";
            return false;
        }
        shader_ = device_->CreateShaderModule(vultra::shaders::compute_bench.data(), vultra::shaders::compute_bench.size(),
                                              error);
        if (!shader_) return false;

        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layout_info.bindingCount = 1;
        layout_info.pBindings = &binding;
        VkResult vk = fn.vkCreateDescriptorSetLayout(device_->handle(), &layout_info, nullptr, &descriptor_layout_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkCreateDescriptorSetLayout failed";
            return false;
        }

        VkPushConstantRange range{};
        range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        range.offset = 0;
        range.size = sizeof(ComputePushConstants);
        VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipeline_layout_info.setLayoutCount = 1;
        pipeline_layout_info.pSetLayouts = &descriptor_layout_;
        pipeline_layout_info.pushConstantRangeCount = 1;
        pipeline_layout_info.pPushConstantRanges = &range;
        vk = fn.vkCreatePipelineLayout(device_->handle(), &pipeline_layout_info, nullptr, &pipeline_layout_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkCreatePipelineLayout failed";
            return false;
        }

        VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline_info.stage.module = shader_;
        pipeline_info.stage.pName = "main";
        pipeline_info.layout = pipeline_layout_;
        vk = fn.vkCreateComputePipelines(device_->handle(), VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkCreateComputePipelines failed (VkResult " + std::to_string(static_cast<int>(vk)) +
                                ")";
            return false;
        }

        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        pool_size.descriptorCount = 1;
        VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool_info.maxSets = 1;
        pool_info.poolSizeCount = 1;
        pool_info.pPoolSizes = &pool_size;
        vk = fn.vkCreateDescriptorPool(device_->handle(), &pool_info, nullptr, &descriptor_pool_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkCreateDescriptorPool failed";
            return false;
        }
        VkDescriptorSetAllocateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        set_info.descriptorPool = descriptor_pool_;
        set_info.descriptorSetCount = 1;
        set_info.pSetLayouts = &descriptor_layout_;
        vk = fn.vkAllocateDescriptorSets(device_->handle(), &set_info, &descriptor_set_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkAllocateDescriptorSets failed";
            return false;
        }

        command_buffer_ = device_->AllocateComputeCommandBuffer(error);
        if (!command_buffer_) return false;
        fence_ = device_->CreateFence(false, error);
        if (!fence_) return false;
        query_pool_ = device_->CreateTimestampQueryPool(3, error);
        if (!query_pool_) return false;
        return true;
    }

    gpu::GpuInfo info_;
    std::unique_ptr<vk::Device> device_;
    VkShaderModule shader_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptor_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet descriptor_set_ = VK_NULL_HANDLE;
    VkCommandBuffer command_buffer_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkQueryPool query_pool_ = VK_NULL_HANDLE;
    vk::BufferAllocation output_;
    vk::BufferAllocation staging_;
    uint32_t width_ = 0;
    uint32_t rows_ = 0;
    uint32_t row_offset_ = 0;
};

struct WorkerRun {
    std::unique_ptr<ComputeWorker> worker;
    double throughput = 0.0;
    bool calibrated = false;
};

bool RunSingleIterations(ComputeWorker& worker, uint32_t iterations, uint32_t passes, uint32_t seed,
                         std::vector<IterationSample>* samples, std::string* error) {
    for (uint32_t i = 0; i < iterations + 1; ++i) { // first is warm-up
        const double wall_start = NowMs();
        if (!worker.Record(passes, seed, error) || !worker.Submit(error)) return false;
        if (!worker.Wait(error)) return false;
        const double wall_ms = NowMs() - wall_start;
        TimestampCapture capture;
        if (!worker.Collect(&capture, error)) return false;
        if (i == 0) continue;

        IterationSample sample;
        sample.wall_ms = wall_ms;
        const double exec_ms = TicksToMs(capture.mid - capture.start, worker.device().compute_timestamp_valid_bits(),
                                         worker.device().info().timestamp_period);
        const double copy_ms = TicksToMs(capture.end - capture.mid, worker.device().compute_timestamp_valid_bits(),
                                         worker.device().info().timestamp_period);
        sample.gpu_busy_ms = exec_ms;
        sample.transfer_ms = copy_ms;
        sample.per_gpu_ms.push_back(exec_ms);
        sample.checksum = worker.Checksum();
        samples->push_back(sample);
    }
    return true;
}

void FinalizeStats(RunSide* side) {
    if (side->samples.empty()) return;
    std::vector<double> walls;
    std::vector<double> gpus;
    std::vector<double> transfers;
    walls.reserve(side->samples.size());
    gpus.reserve(side->samples.size());
    transfers.reserve(side->samples.size());
    for (const auto& sample : side->samples) {
        walls.push_back(sample.wall_ms);
        gpus.push_back(sample.gpu_busy_ms);
        transfers.push_back(sample.transfer_ms);
    }
    side->median_wall_ms = Median(walls);
    side->median_gpu_ms = Median(gpus);
    side->median_transfer_ms = Median(transfers);
    side->checksum = side->samples.back().checksum;
}

} // namespace

BenchmarkResult RunComputeBenchmark(vk::Loader& loader, const std::vector<gpu::GpuInfo>& gpus,
                                    const BenchmarkOptions& options, const ProgressCallback& progress) {
    BenchmarkResult result;
    result.kind = "compute";
    result.width = options.width;
    result.height = options.height;

    const auto report_progress = [&](const std::string& message) {
        if (progress) progress("compute: " + message);
        log::Write(log::Level::Info, "bench", "compute: " + message);
    };

    std::vector<gpu::GpuInfo> selected;
    for (const auto& gpu : gpus) {
        if (!gpu.usable_for_benchmark()) continue;
        if (!options.gpu_indices.empty() &&
            std::find(options.gpu_indices.begin(), options.gpu_indices.end(), gpu.index) ==
                options.gpu_indices.end()) {
            continue;
        }
        selected.push_back(gpu);
    }
    if (selected.empty()) {
        result.status = "failed";
        result.message = "no usable Vulkan GPU (graphics+compute queue and timestamps required)";
        return result;
    }
    SortGpusForBenchmark(selected);
    if (!options.multi_gpu && selected.size() > 1) {
        // An explicit single-GPU run must not create unused logical devices.
        selected.resize(1);
    }

    report_progress("creating " + std::to_string(selected.size()) + " logical device(s)");
    std::vector<WorkerRun> workers;
    std::string error;
    for (const auto& gpu : selected) {
        auto worker = ComputeWorker::Create(loader, gpu, options.width, &error);
        if (!worker) {
            log::Write(log::Level::Warn, "bench", "excluded " + gpu.name + ": " + error);
            continue;
        }
        WorkerRun run;
        run.worker = std::move(worker);
        workers.push_back(std::move(run));
    }
    if (workers.empty()) {
        result.status = "failed";
        result.message = "unable to create a logical device for any GPU";
        return result;
    }
    result.reference_gpu = workers.front().worker->info().name;
    result.single.label = "single GPU (" + result.reference_gpu + ")";

    // Calibration: measure relative throughput for weighted row allocation.
    if (options.multi_gpu && workers.size() > 1) {
        report_progress("calibrating per-GPU throughput");
        for (auto& entry : workers) {
            const uint32_t calibration_width = std::min<uint32_t>(options.width, 1024);
            const uint32_t calibration_rows = std::min<uint32_t>(options.height, 384);
            const uint32_t calibration_passes = std::min<uint32_t>(options.compute_passes, 64);
            (void)calibration_width;
            if (!entry.worker->AllocateTile(calibration_rows, 0, &error)) {
                log::Write(log::Level::Warn, "bench", "calibration allocation failed: " + error);
                continue;
            }
            std::vector<IterationSample> samples;
            if (!RunSingleIterations(*entry.worker, 3, calibration_passes, options.seed, &samples, &error)) {
                log::Write(log::Level::Warn, "bench", "calibration run failed: " + error);
                continue;
            }
            if (samples.empty()) continue;
            std::vector<double> times;
            for (const auto& sample : samples) times.push_back(sample.gpu_busy_ms);
            const double median_ms = Median(times);
            if (median_ms <= 0.0) continue;
            const double work = static_cast<double>(options.width) * calibration_rows * calibration_passes;
            entry.throughput = work / median_ms;
            entry.calibrated = true;
        }
    }

    // Single-GPU reference on the first selected GPU.
    report_progress("single-GPU reference (" + workers.front().worker->info().name + ")");
    if (!workers.front().worker->AllocateTile(options.height, 0, &error)) {
        result.status = "failed";
        result.message = "single-GPU allocation failed: " + error;
        return result;
    }
    if (!RunSingleIterations(*workers.front().worker, options.iterations, options.compute_passes, options.seed,
                             &result.single.samples, &error)) {
        result.status = "failed";
        result.message = "single-GPU run failed: " + error;
        return result;
    }
    FinalizeStats(&result.single);

    bool deterministic = true;
    for (const auto& sample : result.single.samples) {
        if (sample.checksum != result.single.checksum) deterministic = false;
    }
    if (!deterministic) {
        result.status = "failed";
        result.message = "single-GPU output is not deterministic across iterations";
        return result;
    }
    result.single.executed = true;
    result.participating_gpus = {workers.front().worker->info().index};

    std::vector<uint32_t> reference_pixels(
        static_cast<size_t>(options.width) * static_cast<size_t>(options.height), 0);
    workers.front().worker->ComposeInto(reference_pixels.data(), options.width);
    const uint64_t reference_checksum = checksum::Fnv1a64(
        reference_pixels.data(), reference_pixels.size() * sizeof(uint32_t));
    if (reference_checksum != result.single.checksum) {
        result.status = "failed";
        result.message = "internal reference composition mismatch";
        return result;
    }

    if (!options.multi_gpu) {
        result.success = true;
        result.status = "single-gpu-only";
        result.distributed = false;
        result.speedup = 1.0;
        result.message = "multi-GPU disabled by configuration; distributed validation not requested";
        return result;
    }
    if (workers.size() < 2) {
        result.success = false;
        result.status = "distributed-skipped";
        result.distributed = false;
        result.speedup = 1.0;
        result.message = "only one usable GPU; distributed validation was requested but did not run";
        return result;
    }

    std::vector<WorkerRun*> calibrated;
    std::vector<double> throughputs;
    for (auto& entry : workers) {
        if (entry.calibrated) {
            calibrated.push_back(&entry);
            throughputs.push_back(entry.throughput);
        }
    }
    if (calibrated.size() < 2) {
        result.success = false;
        result.status = "distributed-skipped";
        result.distributed = false;
        result.speedup = 1.0;
        result.message = "fewer than two GPUs passed calibration; distributed validation did not run";
        return result;
    }

    auto weights = sched::WeightsFromThroughput(throughputs);
    if (weights.empty()) {
        result.success = false;
        result.status = "failed";
        result.distributed = false;
        result.speedup = 1.0;
        result.message = "invalid calibration weights; distributed validation could not start";
        return result;
    }
    const sched::PartitionPlan plan = sched::PlanWeightedRows(weights, options.height, 16);
    if (!plan.valid) {
        result.success = false;
        result.status = "failed";
        result.distributed = false;
        result.message = "partition planning failed: " + plan.error;
        return result;
    }
    if (!DistributedCoverageComplete(calibrated.size(), plan.tiles.size())) {
        result.success = false;
        result.status = "distributed-skipped";
        result.distributed = false;
        result.distributed_validated = false;
        result.speedup = 1.0;
        result.message = std::to_string(options.height) + " row(s) produced " + std::to_string(plan.tiles.size()) +
                         " participating GPU tile(s) for " + std::to_string(calibrated.size()) +
                         " calibrated GPUs; distributed validation requires at least two participating GPUs";
        return result;
    }
    result.weights = weights;

    report_progress("distributing " + std::to_string(options.height) + " rows across " +
                    std::to_string(calibrated.size()) + " GPUs");
    std::vector<ComputeWorker*> active;
    active.reserve(plan.tiles.size());
    for (const auto& tile : plan.tiles) {
        ComputeWorker* worker = calibrated[tile.gpu_index]->worker.get();
        if (!worker->AllocateTile(tile.row_count, tile.row_start, &error)) {
            result.success = false;
            result.status = "failed";
            result.distributed = false;
            result.tiles.clear();
            result.weights.clear();
            result.message = "distributed allocation failed: " + error;
            return result;
        }
        active.push_back(worker);
        sched::Tile reported{tile.gpu_index, tile.row_start, tile.row_count};
        // Map the plan index to the physical GPU index for the report.
        reported.gpu_index = worker->info().index;
        result.tiles.push_back(reported);
    }

    result.multi.label = "distributed (" + std::to_string(active.size()) + " GPUs, weighted row tiles)";
    for (const auto* worker : active) {
        const uint32_t index = worker->info().index;
        if (std::find(result.participating_gpus.begin(), result.participating_gpus.end(), index) ==
            result.participating_gpus.end()) {
            result.participating_gpus.push_back(index);
        }
    }

    std::vector<uint32_t> composed(reference_pixels.size(), 0);
    std::vector<double> compose_times;
    std::string multi_error;
    bool failed = false;

    for (uint32_t iteration = 0; iteration < options.iterations + 1; ++iteration) { // warm-up + measured
        const double wall_start = NowMs();
        for (auto* worker : active) {
            if (!worker->Record(options.compute_passes, options.seed, &multi_error) ||
                !worker->Submit(&multi_error)) {
                failed = true;
                break;
            }
        }
        if (failed) break;

        for (auto* worker : active) {
            if (!worker->Wait(&multi_error)) {
                failed = true;
                break;
            }
        }
        if (failed) break;

        std::vector<TimestampCapture> captures(active.size());
        double max_exec = 0.0;
        double max_copy = 0.0;
        std::vector<double> per_gpu;
        per_gpu.reserve(active.size());
        for (size_t i = 0; i < active.size(); ++i) {
            if (!active[i]->Collect(&captures[i], &multi_error)) {
                failed = true;
                break;
            }
            const double exec_ms =
                TicksToMs(captures[i].mid - captures[i].start, active[i]->device().compute_timestamp_valid_bits(),
                          active[i]->device().info().timestamp_period);
            const double copy_ms =
                TicksToMs(captures[i].end - captures[i].mid, active[i]->device().compute_timestamp_valid_bits(),
                          active[i]->device().info().timestamp_period);
            max_exec = std::max(max_exec, exec_ms);
            max_copy = std::max(max_copy, copy_ms);
            per_gpu.push_back(exec_ms);
        }
        if (failed) break;

        const double compose_start = NowMs();
        for (auto* worker : active) worker->ComposeInto(composed.data(), options.width);
        const double compose_ms = NowMs() - compose_start;
        // End-to-end wall time includes submission, GPU execution, readback and
        // the CPU composition required to assemble the distributed frame.
        const double wall_ms = NowMs() - wall_start;
        if (iteration == 0) continue;

        IterationSample sample;
        sample.wall_ms = wall_ms;
        sample.gpu_busy_ms = max_exec;
        sample.transfer_ms = max_copy;
        sample.per_gpu_ms = per_gpu;
        sample.checksum = checksum::Fnv1a64(composed.data(), composed.size() * sizeof(uint32_t));
        result.multi.samples.push_back(sample);
        compose_times.push_back(compose_ms);
    }

    if (failed) {
        result.success = false;
        result.status = "failed";
        result.message = "distributed run failed: " + multi_error;
        return result;
    }
    result.multi.executed = true;
    FinalizeStats(&result.multi);
    result.multi.compose_ms = Median(compose_times);
    result.distributed = true;
    result.speedup = result.multi.median_wall_ms > 0.0
                         ? result.single.median_wall_ms / result.multi.median_wall_ms
                         : 0.0;

    for (size_t i = 0; i < composed.size(); ++i) {
        if (composed[i] != reference_pixels[i]) ++result.mismatched_pixels;
    }

    bool stable = true;
    for (const auto& sample : result.multi.samples) {
        if (sample.checksum != result.multi.checksum) stable = false;
    }

    if (!stable) {
        result.success = false;
        result.status = "mismatch";
        result.message = "distributed output is not stable across iterations";
        return result;
    }
    if (result.mismatched_pixels != 0) {
        result.success = false;
        result.status = "mismatch";
        result.message = std::to_string(result.mismatched_pixels) +
                         " pixels differ from the single-GPU reference (byte-exact validation required)";
        return result;
    }

    result.success = true;
    result.distributed_validated = true;
    result.status = "validated";
    result.message = "distributed output matches the single-GPU reference byte-for-byte across " +
                     std::to_string(options.iterations) + " measured iterations";
    return result;
}

} // namespace vultra::bench
