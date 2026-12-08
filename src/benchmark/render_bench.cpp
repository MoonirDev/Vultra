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

constexpr VkFormat kRenderFormat = VK_FORMAT_R8G8B8A8_UINT;

struct RenderPushConstants {
    uint32_t row_offset;
    uint32_t layer;
    uint32_t passes;
    uint32_t seed;
};
static_assert(sizeof(RenderPushConstants) == 16, "render push constant layout must match GLSL");

class RenderWorker {
public:
    static std::unique_ptr<RenderWorker> Create(vk::Loader& loader, const gpu::GpuInfo& info, uint32_t width,
                                                std::string* error) {
        auto worker = std::unique_ptr<RenderWorker>(new RenderWorker());
        worker->info_ = info;
        worker->width_ = width;
        worker->device_ = vk::Device::Create(loader, info, false, error);
        if (!worker->device_) return nullptr;
        if (!worker->CreatePipeline(error)) return nullptr;
        return worker;
    }

    ~RenderWorker() {
        if (!device_) return;
        const auto& fn = device_->fn();
        fn.vkDeviceWaitIdle(device_->handle());
        if (query_pool_ != VK_NULL_HANDLE) fn.vkDestroyQueryPool(device_->handle(), query_pool_, nullptr);
        if (fence_ != VK_NULL_HANDLE) fn.vkDestroyFence(device_->handle(), fence_, nullptr);
        if (command_buffer_ != VK_NULL_HANDLE) device_->FreeCommandBuffer(command_buffer_);
        if (framebuffer_ != VK_NULL_HANDLE) fn.vkDestroyFramebuffer(device_->handle(), framebuffer_, nullptr);
        device_->DestroyImage(color_);
        device_->DestroyBuffer(staging_);
        if (render_pass_ != VK_NULL_HANDLE) fn.vkDestroyRenderPass(device_->handle(), render_pass_, nullptr);
        if (pipeline_ != VK_NULL_HANDLE) fn.vkDestroyPipeline(device_->handle(), pipeline_, nullptr);
        if (pipeline_layout_ != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(device_->handle(), pipeline_layout_, nullptr);
        }
        if (fragment_shader_ != VK_NULL_HANDLE) {
            fn.vkDestroyShaderModule(device_->handle(), fragment_shader_, nullptr);
        }
        if (vertex_shader_ != VK_NULL_HANDLE) {
            fn.vkDestroyShaderModule(device_->handle(), vertex_shader_, nullptr);
        }
        device_.reset();
    }

    bool AllocateTile(uint32_t rows, uint32_t row_offset, std::string* error) {
        if (rows == 0) {
            if (error) *error = "render tile must have at least one row";
            return false;
        }
        const auto& fn = device_->fn();
        if (framebuffer_ != VK_NULL_HANDLE) {
            fn.vkDestroyFramebuffer(device_->handle(), framebuffer_, nullptr);
            framebuffer_ = VK_NULL_HANDLE;
        }
        device_->DestroyImage(color_);
        device_->DestroyBuffer(staging_);

        rows_ = rows;
        row_offset_ = row_offset;
        color_ = device_->CreateImage2D(width_, rows_, kRenderFormat,
                                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                        VK_IMAGE_ASPECT_COLOR_BIT, error);
        if (!color_.image) return false;
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(width_) * rows * sizeof(uint32_t);
        staging_ = device_->CreateBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                         error, true);
        if (!staging_.buffer) return false;

        VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        framebuffer_info.renderPass = render_pass_;
        framebuffer_info.attachmentCount = 1;
        framebuffer_info.pAttachments = &color_.view;
        framebuffer_info.width = width_;
        framebuffer_info.height = rows_;
        framebuffer_info.layers = 1;
        const VkResult vk = fn.vkCreateFramebuffer(device_->handle(), &framebuffer_info, nullptr, &framebuffer_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkCreateFramebuffer failed";
            return false;
        }
        return true;
    }

    bool Record(uint32_t layers, uint32_t passes, uint32_t seed, std::string* error) {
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

        VkClearValue clear{};
        clear.color.uint32[0] = 0;
        clear.color.uint32[1] = 0;
        clear.color.uint32[2] = 0;
        clear.color.uint32[3] = 0;
        VkRenderPassBeginInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        render_pass_info.renderPass = render_pass_;
        render_pass_info.framebuffer = framebuffer_;
        render_pass_info.renderArea.offset = {0, 0};
        render_pass_info.renderArea.extent = {width_, rows_};
        render_pass_info.clearValueCount = 1;
        render_pass_info.pClearValues = &clear;
        fn.vkCmdBeginRenderPass(command_buffer_, &render_pass_info, VK_SUBPASS_CONTENTS_INLINE);
        fn.vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);

        VkViewport viewport{};
        viewport.x = 0.0f;
        viewport.y = 0.0f;
        viewport.width = static_cast<float>(width_);
        viewport.height = static_cast<float>(rows_);
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        fn.vkCmdSetViewport(command_buffer_, 0, 1, &viewport);
        VkRect2D scissor{};
        scissor.offset = {0, 0};
        scissor.extent = {width_, rows_};
        fn.vkCmdSetScissor(command_buffer_, 0, 1, &scissor);

        for (uint32_t layer = 0; layer < layers; ++layer) {
            RenderPushConstants push{row_offset_, layer, passes, seed};
            fn.vkCmdPushConstants(command_buffer_, pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                                  &push);
            fn.vkCmdDraw(command_buffer_, 3, 1, 0, 0);
        }
        fn.vkCmdEndRenderPass(command_buffer_);

        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = color_.image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = 0;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = 1;
        fn.vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        fn.vkCmdWriteTimestamp(command_buffer_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool_, 1);

        VkBufferImageCopy copy{};
        copy.bufferOffset = 0;
        copy.bufferRowLength = width_;
        copy.bufferImageHeight = 0;
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.mipLevel = 0;
        copy.imageSubresource.baseArrayLayer = 0;
        copy.imageSubresource.layerCount = 1;
        copy.imageOffset = {0, 0, 0};
        copy.imageExtent = {width_, rows_, 1};
        fn.vkCmdCopyImageToBuffer(command_buffer_, color_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  staging_.buffer, 1, &copy);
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
        const VkResult vk = fn.vkQueueSubmit(device_->queue(), 1, &submit, fence_);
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
    const gpu::GpuInfo& info() const { return info_; }
    vk::Device& device() { return *device_; }

private:
    RenderWorker() = default;

    bool CreatePipeline(std::string* error) {
        auto& fn = device_->fn();
        if (!fn.vkCmdResetQueryPool || !fn.vkCmdWriteTimestamp) {
            if (error) *error = "GPU/driver lacks Vulkan 1.2 timestamp query support";
            return false;
        }
        vertex_shader_ = device_->CreateShaderModule(vultra::shaders::render_bench_vert.data(),
                                                     vultra::shaders::render_bench_vert.size(), error);
        if (!vertex_shader_) return false;
        fragment_shader_ = device_->CreateShaderModule(vultra::shaders::render_bench_frag.data(),
                                                       vultra::shaders::render_bench_frag.size(), error);
        if (!fragment_shader_) return false;

        VkAttachmentDescription attachment{};
        attachment.format = kRenderFormat;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

        VkAttachmentReference color_ref{};
        color_ref.attachment = 0;
        color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;

        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.srcAccessMask = 0;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        render_pass_info.attachmentCount = 1;
        render_pass_info.pAttachments = &attachment;
        render_pass_info.subpassCount = 1;
        render_pass_info.pSubpasses = &subpass;
        render_pass_info.dependencyCount = 1;
        render_pass_info.pDependencies = &dependency;
        VkResult vk = fn.vkCreateRenderPass(device_->handle(), &render_pass_info, nullptr, &render_pass_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkCreateRenderPass failed";
            return false;
        }

        VkPushConstantRange range{};
        range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        range.offset = 0;
        range.size = sizeof(RenderPushConstants);
        VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout_info.pushConstantRangeCount = 1;
        layout_info.pPushConstantRanges = &range;
        vk = fn.vkCreatePipelineLayout(device_->handle(), &layout_info, nullptr, &pipeline_layout_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkCreatePipelineLayout failed";
            return false;
        }

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex_shader_;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment_shader_;
        stages[1].pName = "main";

        VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo input_assembly{
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        input_assembly.primitiveRestartEnable = VK_FALSE;

        VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport_state.viewportCount = 1;
        viewport_state.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rasterizer{
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.depthClampEnable = VK_FALSE;
        rasterizer.rasterizerDiscardEnable = VK_FALSE;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterizer.depthBiasEnable = VK_FALSE;
        rasterizer.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample{
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineColorBlendAttachmentState blend_attachment{};
        blend_attachment.blendEnable = VK_FALSE;
        blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo color_blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        color_blend.attachmentCount = 1;
        color_blend.pAttachments = &blend_attachment;

        const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = static_cast<uint32_t>(std::size(dynamic_states));
        dynamic.pDynamicStates = dynamic_states;

        VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipeline_info.stageCount = 2;
        pipeline_info.pStages = stages;
        pipeline_info.pVertexInputState = &vertex_input;
        pipeline_info.pInputAssemblyState = &input_assembly;
        pipeline_info.pViewportState = &viewport_state;
        pipeline_info.pRasterizationState = &rasterizer;
        pipeline_info.pMultisampleState = &multisample;
        pipeline_info.pColorBlendState = &color_blend;
        pipeline_info.pDynamicState = &dynamic;
        pipeline_info.layout = pipeline_layout_;
        pipeline_info.renderPass = render_pass_;
        pipeline_info.subpass = 0;
        vk = fn.vkCreateGraphicsPipelines(device_->handle(), VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline_);
        if (vk != VK_SUCCESS) {
            if (error) *error = "vkCreateGraphicsPipelines failed (VkResult " +
                                std::to_string(static_cast<int>(vk)) + ")";
            return false;
        }

        command_buffer_ = device_->AllocateCommandBuffer(error);
        if (!command_buffer_) return false;
        fence_ = device_->CreateFence(false, error);
        if (!fence_) return false;
        query_pool_ = device_->CreateTimestampQueryPool(3, error);
        if (!query_pool_) return false;
        return true;
    }

    gpu::GpuInfo info_;
    std::unique_ptr<vk::Device> device_;
    VkShaderModule vertex_shader_ = VK_NULL_HANDLE;
    VkShaderModule fragment_shader_ = VK_NULL_HANDLE;
    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
    vk::ImageAllocation color_;
    vk::BufferAllocation staging_;
    VkCommandBuffer command_buffer_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkQueryPool query_pool_ = VK_NULL_HANDLE;
    uint32_t width_ = 0;
    uint32_t rows_ = 0;
    uint32_t row_offset_ = 0;
};

struct WorkerRun {
    std::unique_ptr<RenderWorker> worker;
    double throughput = 0.0;
    double link_mib_s = 0.0;
    double link_latency_ms = 0.0;
    bool calibrated = false;
};

bool RunSingleIterations(RenderWorker& worker, uint32_t iterations, uint32_t layers, uint32_t passes, uint32_t seed,
                         std::vector<IterationSample>* samples, std::string* error) {
    for (uint32_t i = 0; i < iterations + 1; ++i) {
        const double wall_start = NowMs();
        if (!worker.Record(layers, passes, seed, error) || !worker.Submit(error)) return false;
        if (!worker.Wait(error)) return false;
        const double wall_ms = NowMs() - wall_start;
        TimestampCapture capture;
        if (!worker.Collect(&capture, error)) return false;
        if (i == 0) continue;

        IterationSample sample;
        sample.wall_ms = wall_ms;
        const double exec_ms = TicksToMs(capture.mid - capture.start, worker.device().timestamp_valid_bits(),
                                         worker.device().info().timestamp_period);
        const double copy_ms = TicksToMs(capture.end - capture.mid, worker.device().timestamp_valid_bits(),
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

BenchmarkResult RunRenderBenchmark(vk::Loader& loader, const std::vector<gpu::GpuInfo>& gpus,
                                   const BenchmarkOptions& options, const ProgressCallback& progress) {
    BenchmarkResult result;
    result.kind = "render";
    if (options.composed_output != nullptr) options.composed_output->clear();
    result.width = options.width;
    result.height = options.height;

    const auto report_progress = [&](const std::string& message) {
        if (progress) progress("render: " + message);
        log::Write(log::Level::Info, "bench", "render: " + message);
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
        result.message = "no usable Vulkan GPU for rendering (graphics+compute queue and timestamps required)";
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
        auto worker = RenderWorker::Create(loader, gpu, options.width, &error);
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
        result.message = "unable to create a graphics device for any GPU";
        return result;
    }
    result.reference_gpu = workers.front().worker->info().name;
    result.single.label = "single GPU (" + result.reference_gpu + ")";

    if (options.multi_gpu && workers.size() > 1) {
        report_progress("calibrating per-GPU throughput");
        for (auto& entry : workers) {
            const uint32_t calibration_rows = std::min<uint32_t>(options.height, 384);
            // Full-depth calibration is only needed by the scheduler cost
            // model; the default benchmark keeps the reduced calibration so
            // its historical weights and tiles stay stable.
            const uint32_t calibration_layers =
                options.scheduler_cost_model
                    ? options.render_layers
                    : std::min<uint32_t>(options.render_layers, 8);
            const uint32_t calibration_passes =
                options.scheduler_cost_model
                    ? options.render_passes
                    : std::min<uint32_t>(options.render_passes, 8);
            if (!entry.worker->AllocateTile(calibration_rows, 0, &error)) {
                log::Write(log::Level::Warn, "bench", "calibration allocation failed: " + error);
                continue;
            }
            std::vector<IterationSample> samples;
            if (!RunSingleIterations(*entry.worker, 3, calibration_layers, calibration_passes, options.seed, &samples,
                                     &error)) {
                log::Write(log::Level::Warn, "bench", "calibration run failed: " + error);
                continue;
            }
            if (samples.empty()) continue;
            std::vector<double> times;
            std::vector<double> transfers;
            std::vector<double> overheads;
            for (const auto& sample : samples) {
                times.push_back(sample.gpu_busy_ms);
                transfers.push_back(sample.transfer_ms);
                overheads.push_back(std::max(
                    0.0, sample.wall_ms - sample.gpu_busy_ms -
                             sample.transfer_ms));
            }
            const double median_ms = Median(times);
            if (median_ms <= 0.0) continue;
            const double work = static_cast<double>(options.width) * calibration_rows *
                                calibration_layers * calibration_passes;
            entry.throughput = work / median_ms;
            const double transfer_ms = Median(transfers);
            const double calibration_mib =
                static_cast<double>(options.width) * calibration_rows * 4.0 /
                (1024.0 * 1024.0);
            if (transfer_ms > 0.0) {
                entry.link_mib_s = calibration_mib / (transfer_ms / 1000.0);
            }
            entry.link_latency_ms = Median(overheads);
            entry.calibrated = true;
        }
    }

    report_progress("single-GPU reference (" + workers.front().worker->info().name + ")");
    if (!workers.front().worker->AllocateTile(options.height, 0, &error)) {
        result.status = "failed";
        result.message = "single-GPU allocation failed: " + error;
        return result;
    }
    if (!RunSingleIterations(*workers.front().worker, options.iterations, options.render_layers,
                             options.render_passes, options.seed, &result.single.samples, &error)) {
        result.status = "failed";
        result.message = "single-GPU render failed: " + error;
        return result;
    }
    FinalizeStats(&result.single);

    bool deterministic = true;
    for (const auto& sample : result.single.samples) {
        if (sample.checksum != result.single.checksum) deterministic = false;
    }
    if (!deterministic) {
        result.status = "failed";
        result.message = "single-GPU render is not deterministic across iterations";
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
        if (options.composed_output != nullptr) *options.composed_output = reference_pixels;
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
    if (options.scheduler_cost_model &&
        calibrated.front() != &workers.front()) {
        result.success = false;
        result.status = "failed";
        result.distributed = false;
        result.scheduler_used = true;
        result.scheduler_target =
            sched::TargetName(options.scheduler_target);
        result.scheduler_primary_gpu =
            workers.front().worker->info().index;
        result.message =
            "scheduler primary GPU did not create and calibrate first";
        result.scheduler_reason = result.message;
        return result;
    }

    std::vector<double> weights;
    sched::PartitionPlan plan;
    if (options.scheduler_cost_model) {
        result.scheduler_used = true;
        result.scheduler_target = sched::TargetName(options.scheduler_target);
        std::vector<sched::GpuCalibration> calibration;
        calibration.reserve(calibrated.size());
        for (auto* entry : calibrated) {
            const uint32_t gpu_index = entry->worker->info().index;
            double link_mib_s = entry->link_mib_s;
            double latency = entry->link_latency_ms;
            const auto link = options.scheduler_link_mib_s.find(gpu_index);
            if (link != options.scheduler_link_mib_s.end()) {
                link_mib_s = link->second;
            }
            const auto latency_entry =
                options.scheduler_latency_ms.find(gpu_index);
            if (latency_entry != options.scheduler_latency_ms.end()) {
                latency = latency_entry->second;
            }
            if (!(link_mib_s > 0.0)) {
                result.success = false;
                result.status = "failed";
                result.distributed = false;
                result.message =
                    "scheduler cost model has no measured link rate for GPU " +
                    std::to_string(gpu_index);
                result.scheduler_reason = result.message;
                return result;
            }
            calibration.push_back(sched::GpuCalibration{
                gpu_index, entry->throughput, link_mib_s, latency});
            if (result.scheduler_gpu_indices.empty()) {
                result.scheduler_primary_gpu = gpu_index;
            }
            result.scheduler_gpu_indices.push_back(gpu_index);
            result.scheduler_link_mib_s.push_back(link_mib_s);
            result.scheduler_latency_ms.push_back(latency);
        }
        result.scheduler_primary_gpu = calibration.front().gpu_index;
        if (options.scheduler_primary_gpu != sched::kAutoPrimaryGpu &&
            options.scheduler_primary_gpu !=
                calibration.front().gpu_index) {
            result.success = false;
            result.status = "failed";
            result.distributed = false;
            result.message =
                "benchmark scheduler primary must be the first calibrated GPU";
            result.scheduler_reason = result.message;
            return result;
        }

        sched::FrameWorkload workload;
        workload.total_rows = options.height;
        workload.minimum_rows = 16;
        workload.work_units_per_row =
            static_cast<double>(options.width) * options.render_layers *
            options.render_passes;
        workload.output_mib_per_row =
            static_cast<double>(options.width) * 4.0 / (1024.0 * 1024.0);
        workload.sync_ms = options.scheduler_sync_ms;
        workload.compose_ms = options.scheduler_compose_ms;

        sched::CostModelConfig config;
        config.target = options.scheduler_target;
        config.primary_gpu = options.scheduler_primary_gpu;
        const auto evaluation =
            sched::EvaluateSchedule(calibration, workload, config);
        if (!evaluation.valid) {
            result.success = false;
            result.status = "failed";
            result.distributed = false;
            result.message =
                "scheduler cost model failed: " + evaluation.error;
            result.scheduler_reason = result.message;
            return result;
        }
        result.scheduler_target = sched::TargetName(config.target);
        result.scheduler_selected_distributed = evaluation.distributed;
        result.scheduler_single_ms = evaluation.single_gpu_ms;
        result.scheduler_distributed_ms = evaluation.distributed_ms;
        result.scheduler_improvement = evaluation.improvement;
        result.scheduler_reason = evaluation.reason;

        if (!evaluation.distributed && options.scheduler_enforce) {
            result.success = true;
            result.status = "distributed-skipped-scheduler";
            result.distributed = false;
            result.distributed_validated = false;
            result.speedup = 1.0;
            result.scheduler_skipped = true;
            result.message = "scheduler selected the single-GPU plan: " +
                             evaluation.reason;
            return result;
        }

        weights = sched::TransferAwareWeights(calibration, workload);
        plan = evaluation.plan;
        if (weights.empty()) {
            result.success = false;
            result.status = "failed";
            result.distributed = false;
            result.message =
                "scheduler transfer-aware weights could not be computed";
            return result;
        }
    } else {
        weights = sched::WeightsFromThroughput(throughputs);
        if (weights.empty()) {
            result.success = false;
            result.status = "failed";
            result.distributed = false;
            result.speedup = 1.0;
            result.message =
                "invalid calibration weights; distributed validation could not start";
            return result;
        }
        plan = sched::PlanWeightedRows(weights, options.height, 16);
    }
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
    std::vector<RenderWorker*> active;
    active.reserve(plan.tiles.size());
    for (const auto& tile : plan.tiles) {
        RenderWorker* worker = calibrated[tile.gpu_index]->worker.get();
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
        reported.gpu_index = worker->info().index;
        result.tiles.push_back(reported);
    }

    result.multi.label = "distributed (" + std::to_string(active.size()) + " GPUs, split-frame row tiles)";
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

    for (uint32_t iteration = 0; iteration < options.iterations + 1; ++iteration) {
        const double wall_start = NowMs();
        for (auto* worker : active) {
            if (!worker->Record(options.render_layers, options.render_passes, options.seed, &multi_error) ||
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
                TicksToMs(captures[i].mid - captures[i].start, active[i]->device().timestamp_valid_bits(),
                          active[i]->device().info().timestamp_period);
            const double copy_ms =
                TicksToMs(captures[i].end - captures[i].mid, active[i]->device().timestamp_valid_bits(),
                          active[i]->device().info().timestamp_period);
            max_exec = std::max(max_exec, exec_ms);
            max_copy = std::max(max_copy, copy_ms);
            per_gpu.push_back(exec_ms);
        }
        if (failed) break;

        const double compose_start = NowMs();
        for (auto* worker : active) worker->ComposeInto(composed.data(), options.width);
        const double compose_ms = NowMs() - compose_start;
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
        result.message = "distributed render failed: " + multi_error;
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
        result.message = "distributed render is not stable across iterations";
        return result;
    }

    if (result.mismatched_pixels != 0) {
        result.success = false;
        result.status = "mismatch";
        const double mismatch_fraction =
            static_cast<double>(result.mismatched_pixels) / static_cast<double>(reference_pixels.size());
        char buffer[160];
        std::snprintf(buffer, sizeof(buffer),
                      "%llu of %zu pixels differ from the single-GPU reference (%.4f%%; exact match required)",
                      static_cast<unsigned long long>(result.mismatched_pixels), reference_pixels.size(),
                      mismatch_fraction * 100.0);
        result.message = buffer;
        return result;
    }

    result.success = true;
    result.distributed_validated = true;
    result.status = "validated";
    result.message = "distributed frame matches the single-GPU reference pixel-for-pixel across " +
                     std::to_string(options.iterations) + " measured iterations";
    if (result.scheduler_used && !result.scheduler_selected_distributed) {
        result.message += " (scheduler recommended single GPU; distributed run kept for measurement)";
    }
    if (options.composed_output != nullptr) *options.composed_output = composed;
    return result;
}

uint32_t AfrFrameGpu(uint32_t frame, uint32_t gpu_count) {
    return gpu_count == 0 ? 0 : frame % gpu_count;
}

uint32_t AfrFrameSeed(uint32_t seed, uint32_t frame) {
    return seed ^ (frame * 0x9E3779B9u);
}

AfrFrameSet RenderAfrFrames(vk::Loader& loader,
                            const std::vector<gpu::GpuInfo>& gpus,
                            const AfrRenderOptions& options) {
    AfrFrameSet result;
    if (options.width == 0 || options.height == 0 || options.unique_frames == 0) {
        result.error = "invalid AFR dimensions or frame count";
        return result;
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
        result.error = "no usable GPU for AFR";
        return result;
    }
    SortGpusForBenchmark(selected);
    result.single_gpu_fallback = selected.size() < 2;

    std::string error;
    std::vector<std::unique_ptr<RenderWorker>> workers;
    for (const auto& gpu : selected) {
        auto worker = RenderWorker::Create(loader, gpu, options.width, &error);
        if (!worker || !worker->AllocateTile(options.height, 0, &error)) {
            if (workers.empty()) {
                result.error = "AFR device/full-frame allocation failed: " + error;
                return result;
            }
            log::Write(log::Level::Warn, "bench",
                       "AFR excluded " + gpu.name + ": " + error);
            continue;
        }
        result.gpu_indices.push_back(gpu.index);
        result.gpu_names.push_back(gpu.name);
        workers.push_back(std::move(worker));
    }
    if (workers.size() < 2) result.single_gpu_fallback = true;
    if (options.force_secondary_mismatch &&
        (workers.size() < 2 || options.unique_frames < 2)) {
        result.error =
            "forced AFR fallback requires at least two GPUs and two unique frames";
        return result;
    }

    const auto render_frame = [&](RenderWorker& worker, uint32_t seed,
                                  std::vector<uint32_t>* pixels,
                                  std::string* error_text) {
        std::vector<IterationSample> samples;
        if (!RunSingleIterations(worker, 1, options.layers, options.passes, seed,
                                 &samples, error_text)) {
            return false;
        }
        pixels->resize(static_cast<size_t>(options.width) * options.height);
        worker.ComposeInto(pixels->data(), options.width);
        return true;
    };

    const uint32_t gpu_count = static_cast<uint32_t>(workers.size());
    for (uint32_t frame = 0; frame < options.unique_frames; ++frame) {
        const uint32_t slot = AfrFrameGpu(frame, gpu_count);
        const uint32_t frame_seed = AfrFrameSeed(options.seed, frame);
        std::vector<uint32_t> pixels;
        bool ok = render_frame(*workers[slot], frame_seed, &pixels, &error);
        bool fell_back = false;
        if (!ok && slot != 0) {
            log::Write(log::Level::Warn, "bench",
                       "AFR frame " + std::to_string(frame) +
                           " render failed; falling back to the primary GPU: " + error);
            ok = render_frame(*workers[0], frame_seed, &pixels, &error);
            fell_back = true;
        }
        if (!ok) {
            result.error = "AFR frame render failed: " + error;
            return result;
        }
        if (options.force_secondary_mismatch && slot != 0 && !fell_back &&
            !pixels.empty()) {
            pixels[0] ^= 0xFFu;
        }
        if (slot != 0 && !fell_back) {
            std::vector<uint32_t> reference;
            if (!render_frame(*workers[0], frame_seed, &reference, &error)) {
                result.error = "AFR primary reference render failed: " + error;
                return result;
            }
            if (pixels != reference) {
                log::Write(log::Level::Warn, "bench",
                           "AFR frame " + std::to_string(frame) +
                               " differs from the primary reference; using fallback");
                pixels = reference;
                fell_back = true;
            }
        }
        if (fell_back) ++result.fallback_frames;
        result.frames.push_back(std::move(pixels));
        result.frame_gpu_slots.push_back(slot);
        result.frame_assigned_gpu_indices.push_back(result.gpu_indices[slot]);
        result.frame_gpu_indices.push_back(
            fell_back ? result.gpu_indices[0] : result.gpu_indices[slot]);
        result.fallback.push_back(fell_back);
        result.checksums.push_back(checksum::Fnv1a64(
            result.frames.back().data(),
            result.frames.back().size() * sizeof(uint32_t)));
    }
    result.success = result.frames.size() == options.unique_frames;
    return result;
}

} // namespace vultra::bench
