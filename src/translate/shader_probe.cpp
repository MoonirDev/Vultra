#include "vultra/translate/shader_probe.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/present/presenter.hpp"
#include "vultra/translate/app_capture.hpp"
#include "vultra/vulkan/device.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"
#include "vultra_shaders_embedded.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace vultra::translate {
namespace {

constexpr uint32_t kWidth = 256;
constexpr uint32_t kHeight = 256;
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr uint8_t kExpectedRgba[4] = {64, 128, 191, 255};

std::string HexHash(uint64_t value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%016llx",
                  static_cast<unsigned long long>(value));
    return buffer;
}

struct TempFileGuard {
    std::filesystem::path path;
    ~TempFileGuard() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

uint64_t HashBytes(const std::vector<uint8_t>& bytes) {
    return bytes.empty() ? 0 : checksum::Fnv1a64(bytes.data(), bytes.size());
}

bool ReadFile(const std::filesystem::path& path, std::vector<uint8_t>* data) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    data->assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return true;
}

bool WriteFile(const std::filesystem::path& path, const std::vector<uint8_t>& data) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    stream.write(reinterpret_cast<const char*>(data.data()),
                 static_cast<std::streamsize>(data.size()));
    return stream.good();
}

std::filesystem::path MakeTempDir(std::string* error) {
    wchar_t temp_directory[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, temp_directory) == 0) {
        if (error) *error = "GetTempPathW failed";
        return {};
    }
    wchar_t unique_name[MAX_PATH] = {};
    if (GetTempFileNameW(temp_directory, L"vul", 0, unique_name) == 0) {
        if (error) *error = "GetTempFileNameW failed";
        return {};
    }
    DeleteFileW(unique_name);
    if (!CreateDirectoryW(unique_name, nullptr)) {
        if (error) *error = "failed to create a temporary directory";
        return {};
    }
    return std::filesystem::path(unique_name);
}

struct TempDirGuard {
    std::filesystem::path path;
    ~TempDirGuard() {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    }
};

std::filesystem::path FindTool(const wchar_t* name) {
    wchar_t sdk[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"VULKAN_SDK", sdk, MAX_PATH) > 0) {
        const std::filesystem::path candidate =
            std::filesystem::path(sdk) / L"Bin" / name;
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec) && !ec) return candidate;
    }
    wchar_t found[MAX_PATH] = {};
    if (SearchPathW(nullptr, name, nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::filesystem::path(found);
    }
    return {};
}

bool RunTool(const std::filesystem::path& tool, const std::string& arguments,
             const std::filesystem::path& working_directory, int32_t* exit_code,
             std::string* error) {
    std::wstring command_line = L"\"" + tool.wstring() + L"\" ";
    command_line += platform::WideFromUtf8(arguments);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(tool.c_str(), command_line.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, working_directory.c_str(), &startup,
                        &process)) {
        if (error) *error = "CreateProcessW failed for " + platform::Utf8FromWide(tool.wstring());
        return false;
    }
    const DWORD wait = WaitForSingleObject(process.hProcess, 60000);
    if (wait != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        if (error) *error = "tool timed out";
        return false;
    }
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    *exit_code = static_cast<int32_t>(code);
    return true;
}

struct VulkanRenderResult {
    bool pipeline_created = false;
    bool render_ok = false;
    bool pixels_match = false;
    std::string gpu_name;
    bool validation_enabled = false;
    uint64_t checksum = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels;
    std::string validation_note;
    std::string error;
};

VulkanRenderResult RenderSpirv(
    const std::vector<uint8_t>& vs_spirv, const std::vector<uint8_t>& ps_spirv,
    const std::string& vs_entry, const std::string& ps_entry, bool validation,
    const std::array<float, 4>& color = {0.25f, 0.5f, 0.75f, 1.0f},
    const std::vector<uint8_t>& uniform_data = {}) {
    const bool game_vertex_shader = !uniform_data.empty();
    VulkanRenderResult result;
    vk::Loader loader;
    std::string error;
    if (!loader.Initialize(&error)) {
        result.error = error;
        return result;
    }
    vk::Instance::Options instance_options;
    instance_options.enable_validation = validation;
    instance_options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, instance_options, &error);
    if (!instance) {
        result.error = error;
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_note = std::string(instance->validation_note());
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = nullptr;
    for (const auto& gpu : gpus) {
        if (gpu.usable_for_benchmark()) {
            selected = &gpu;
            result.gpu_name = gpu.name;
            break;
        }
    }
    if (selected == nullptr) {
        result.error = "no usable Vulkan GPU found";
        return result;
    }
    auto device = vk::Device::Create(loader, *selected, validation, &error);
    if (!device) {
        result.error = error;
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    VkShaderModule vs = device->CreateShaderModule(vs_spirv.data(), vs_spirv.size(), &error);
    VkShaderModule ps = device->CreateShaderModule(ps_spirv.data(), ps_spirv.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.error = error.empty() ? "vkCreateShaderModule failed" : error;
        if (vs) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps) fn.vkDestroyShaderModule(handle, ps, nullptr);
        return result;
    }

    auto image = device->CreateImage2D(
        kWidth, kHeight, kFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    auto staging = device->CreateBuffer(
        static_cast<VkDeviceSize>(kWidth) * kHeight * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    std::vector<float> vertices = {-1.0f, -1.0f, 0.0f, 3.0f, -1.0f, 0.0f, -1.0f, 3.0f, 0.0f};
    if (game_vertex_shader) {
        vertices.clear();
        const float positions[3][3] = {{-1.0f, -1.0f, 0.0f},
                                       {3.0f, -1.0f, 0.0f},
                                       {-1.0f, 3.0f, 0.0f}};
        for (const auto& position : positions) {
            vertices.push_back(position[0]);
            vertices.push_back(position[1]);
            vertices.push_back(position[2]);
            vertices.push_back(color[0]);
            vertices.push_back(color[1]);
            vertices.push_back(color[2]);
            vertices.push_back(color[3]);
        }
    }
    std::vector<uint8_t> uniform_bytes;
    if (game_vertex_shader) {
        uniform_bytes = uniform_data;
    } else {
        uniform_bytes.resize(sizeof(float) * color.size());
        std::memcpy(uniform_bytes.data(), color.data(), uniform_bytes.size());
    }
    auto vertex_buffer = device->CreateBuffer(
        vertices.size() * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    auto uniform_buffer = device->CreateBuffer(
        uniform_bytes.size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    if (!image.image || !staging.buffer || !vertex_buffer.buffer || !uniform_buffer.buffer) {
        result.error = error.empty() ? "Vulkan buffer/image creation failed" : error;
        device->DestroyImage(image);
        device->DestroyBuffer(staging);
        device->DestroyBuffer(vertex_buffer);
        device->DestroyBuffer(uniform_buffer);
        fn.vkDestroyShaderModule(handle, vs, nullptr);
        fn.vkDestroyShaderModule(handle, ps, nullptr);
        return result;
    }
    std::memcpy(vertex_buffer.mapped, vertices.data(), vertices.size() * sizeof(float));
    std::memcpy(uniform_buffer.mapped, uniform_bytes.data(), uniform_bytes.size());

    const auto destroy = [&]() {
        if (pipeline != VK_NULL_HANDLE) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        }
        if (set_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, set_layout, nullptr);
        }
        if (framebuffer != VK_NULL_HANDLE) {
            fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        }
        if (render_pass != VK_NULL_HANDLE) {
            fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        }
        device->DestroyImage(image);
        device->DestroyBuffer(staging);
        device->DestroyBuffer(vertex_buffer);
        device->DestroyBuffer(uniform_buffer);
        fn.vkDestroyShaderModule(handle, vs, nullptr);
        fn.vkDestroyShaderModule(handle, ps, nullptr);
    };

    VkAttachmentDescription attachment{};
    attachment.format = kFormat;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = 1;
    render_pass_info.pAttachments = &attachment;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    VkResult vk = fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass);
    if (vk != VK_SUCCESS) {
        result.error = "vkCreateRenderPass failed";
        destroy(); return result;
    }

    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &image.view;
    framebuffer_info.width = kWidth;
    framebuffer_info.height = kHeight;
    framebuffer_info.layers = 1;
    vk = fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer);
    if (vk != VK_SUCCESS) {
        result.error = "vkCreateFramebuffer failed";
        destroy(); return result;
    }

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo set_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_layout_info.bindingCount = 1;
    set_layout_info.pBindings = &binding;
    vk = fn.vkCreateDescriptorSetLayout(handle, &set_layout_info, nullptr, &set_layout);
    if (vk != VK_SUCCESS) {
        result.error = "vkCreateDescriptorSetLayout failed";
        destroy(); return result;
    }
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &set_layout;
    vk = fn.vkCreatePipelineLayout(handle, &layout_info, nullptr, &pipeline_layout);
    if (vk != VK_SUCCESS) {
        result.error = "vkCreatePipelineLayout failed";
        destroy(); return result;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = vs_entry.c_str();
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = ps_entry.c_str();
    VkVertexInputBindingDescription vertex_binding{
        0, game_vertex_shader ? sizeof(float) * 7 : sizeof(float) * 3,
        VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription vertex_attributes[2] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(float) * 3}};
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &vertex_binding;
    vertex_input.vertexAttributeDescriptionCount = game_vertex_shader ? 2 : 1;
    vertex_input.pVertexAttributeDescriptions = vertex_attributes;
    VkPipelineInputAssemblyStateCreateInfo input_assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport_state{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rasterizer{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                      VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = 1;
    color_blend.pAttachments = &blend_attachment;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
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
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    vk = fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
    if (vk != VK_SUCCESS) {
        result.error = "vkCreateGraphicsPipelines failed";
        destroy(); return result;
    }
    result.pipeline_created = true;

    {
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
        VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool_info.maxSets = 1;
        pool_info.poolSizeCount = 1;
        pool_info.pPoolSizes = &pool_size;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        vk = fn.vkCreateDescriptorPool(handle, &pool_info, nullptr, &pool);
        if (vk != VK_SUCCESS) {
            result.error = "vkCreateDescriptorPool failed";
            destroy(); return result;
        }
        VkDescriptorSetAllocateInfo alloc_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc_info.descriptorPool = pool;
        alloc_info.descriptorSetCount = 1;
        alloc_info.pSetLayouts = &set_layout;
        VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
        vk = fn.vkAllocateDescriptorSets(handle, &alloc_info, &descriptor_set);
        if (vk != VK_SUCCESS) {
            fn.vkDestroyDescriptorPool(handle, pool, nullptr);
            result.error = "vkAllocateDescriptorSets failed";
            destroy(); return result;
        }
        VkDescriptorBufferInfo buffer_info{uniform_buffer.buffer, 0, uniform_bytes.size()};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = descriptor_set;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &buffer_info;
        fn.vkUpdateDescriptorSets(handle, 1, &write, 0, nullptr);

        VkCommandBuffer command_buffer = device->AllocateCommandBuffer(&error);
        VkFence fence = command_buffer ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
        if (!command_buffer || !fence) {
            if (command_buffer) device->FreeCommandBuffer(command_buffer);
            if (fence) fn.vkDestroyFence(handle, fence, nullptr);
            fn.vkDestroyDescriptorPool(handle, pool, nullptr);
            result.error = error.empty() ? "Vulkan command buffer/fence creation failed" : error;
            destroy();
            return result;
        }
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        fn.vkBeginCommandBuffer(command_buffer, &begin);
        VkClearValue clear{};
        clear.color.float32[3] = 1.0f;
        VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        render_begin.renderPass = render_pass;
        render_begin.framebuffer = framebuffer;
        render_begin.renderArea.extent = {kWidth, kHeight};
        render_begin.clearValueCount = 1;
        render_begin.pClearValues = &clear;
        fn.vkCmdBeginRenderPass(command_buffer, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
        fn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        fn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout,
                                   0, 1, &descriptor_set, 0, nullptr);
        const VkDeviceSize offset = 0;
        fn.vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertex_buffer.buffer, &offset);
        VkViewport viewport{0.0f, 0.0f, static_cast<float>(kWidth),
                            static_cast<float>(kHeight), 0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, {kWidth, kHeight}};
        fn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
        fn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
        fn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
        fn.vkCmdEndRenderPass(command_buffer);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, nullptr, 0,
                                nullptr);
        VkBufferImageCopy copy{};
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent = {kWidth, kHeight, 1};
        fn.vkCmdCopyImageToBuffer(command_buffer, image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &copy);
        fn.vkEndCommandBuffer(command_buffer);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command_buffer;
        vk = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
        if (vk != VK_SUCCESS || fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) !=
                                    VK_SUCCESS) {
            fn.vkDestroyDescriptorPool(handle, pool, nullptr);
            device->FreeCommandBuffer(command_buffer);
            fn.vkDestroyFence(handle, fence, nullptr);
            result.error = "Vulkan submit/wait failed";
            destroy(); return result;
        }
        result.render_ok = true;
        const auto* pixels = static_cast<const uint8_t*>(staging.mapped);
        if (pixels != nullptr) {
            bool match = true;
            uint64_t hash = 14695981039346656037ull;
            for (uint32_t y = 0; y < kHeight; ++y) {
                for (uint32_t x = 0; x < kWidth; ++x) {
                    const uint8_t* pixel = pixels + (static_cast<size_t>(y) * kWidth + x) * 4;
                    for (size_t channel = 0; channel < 4; ++channel) {
                        const int difference =
                            static_cast<int>(pixel[channel]) - kExpectedRgba[channel];
                        if (difference < -1 || difference > 1) match = false;
                    }
                }
            }
            hash = checksum::Fnv1a64(pixels, static_cast<size_t>(kWidth) * kHeight * 4, hash);
            result.checksum = hash;
            result.pixels_match = match;
            result.width = kWidth;
            result.height = kHeight;
            result.pixels.assign(pixels, pixels + static_cast<size_t>(kWidth) * kHeight * 4);
        } else {
            result.error = "staging buffer was not mapped";
        }
        device->FreeCommandBuffer(command_buffer);
        fn.vkDestroyFence(handle, fence, nullptr);
        fn.vkDestroyDescriptorPool(handle, pool, nullptr);
    }

    destroy();
    return result;
}

} // namespace

ShaderProbeResult RunShaderProbe(bool validation, bool present) {
    ShaderProbeResult result;
    result.outcome = "shader-probe";
    result.validation_requested = validation;
    result.present_requested = present;
    result.width = kWidth;
    result.height = kHeight;
    result.format = "R8G8B8A8_UNORM";

    const auto app = RunAppCapture();
    result.app_capture_ok = app.success;
    result.shaders_captured = static_cast<uint32_t>(app.shaders.size());
    if (!app.success) {
        result.outcome = "setup-failed";
        result.error = "app capture failed: " + app.error;
        return result;
    }
    const CapturedShader* vs = nullptr;
    const CapturedShader* ps = nullptr;
    for (const auto& shader : app.shaders) {
        if (shader.stage == "vs" && vs == nullptr) vs = &shader;
        if (shader.stage == "ps" && ps == nullptr) ps = &shader;
    }
    if (vs == nullptr || ps == nullptr || vs->source.empty() || ps->source.empty() ||
        vs->bytecode.empty() || ps->bytecode.empty()) {
        result.outcome = "failed";
        result.error = "captured vertex/pixel shader is missing";
        return result;
    }
    result.vs_dxbc_bytes = static_cast<uint32_t>(vs->bytecode.size());
    result.ps_dxbc_bytes = static_cast<uint32_t>(ps->bytecode.size());
    result.vs_dxbc_hash = HexHash(HashBytes(vs->bytecode));
    result.ps_dxbc_hash = HexHash(HashBytes(ps->bytecode));

    const std::filesystem::path dxc = FindTool(L"dxc.exe");
    const std::filesystem::path spirv_val = FindTool(L"spirv-val.exe");
    result.dxc_found = !dxc.empty();
    result.dxc_path = dxc.empty() ? "" : platform::Utf8FromWide(dxc.wstring());
    result.spirv_val_found = !spirv_val.empty();
    result.spirv_val_path =
        spirv_val.empty() ? "" : platform::Utf8FromWide(spirv_val.wstring());
    if (dxc.empty() || spirv_val.empty()) {
        result.outcome = "setup-failed";
        result.error = dxc.empty() ? "dxc.exe was not found (Vulkan SDK or PATH)"
                                   : "spirv-val.exe was not found (Vulkan SDK or PATH)";
        return result;
    }

    std::string temp_error;
    TempDirGuard temp_guard{MakeTempDir(&temp_error)};
    if (temp_guard.path.empty()) {
        result.outcome = "setup-failed";
        result.error = temp_error;
        return result;
    }
    const auto vs_source_path = temp_guard.path / L"vs.hlsl";
    const auto ps_source_path = temp_guard.path / L"ps.hlsl";
    const auto vs_path = temp_guard.path / L"vs.spv";
    const auto ps_path = temp_guard.path / L"ps.spv";
    if (!WriteFile(vs_source_path, vs->source) || !WriteFile(ps_source_path, ps->source)) {
        result.outcome = "setup-failed";
        result.error = "failed to write the captured HLSL source";
        return result;
    }

    int32_t exit_code = 1;
    const std::string vs_args = "-spirv -T vs_6_0 -E \"" + vs->entry + "\" -Fo \"" +
                                platform::Utf8FromWide(vs_path.wstring()) + "\" \"" +
                                platform::Utf8FromWide(vs_source_path.wstring()) + "\"";
    const std::string ps_args = "-spirv -T ps_6_0 -E \"" + ps->entry + "\" -Fo \"" +
                                platform::Utf8FromWide(ps_path.wstring()) + "\" \"" +
                                platform::Utf8FromWide(ps_source_path.wstring()) + "\"";
    if (!RunTool(dxc, vs_args, temp_guard.path, &exit_code, &result.error_detail) ||
        exit_code != 0) {
        result.outcome = "failed";
        result.error = "dxc vertex compilation failed";
        return result;
    }
    result.vs_compile_ok = true;
    if (!RunTool(dxc, ps_args, temp_guard.path, &exit_code, &result.error_detail) ||
        exit_code != 0) {
        result.outcome = "failed";
        result.error = "dxc pixel compilation failed";
        return result;
    }
    result.ps_compile_ok = true;

    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> ps_spirv;
    if (!ReadFile(vs_path, &vs_spirv) || !ReadFile(ps_path, &ps_spirv) ||
        vs_spirv.size() < 4 || ps_spirv.size() < 4) {
        result.outcome = "failed";
        result.error = "SPIR-V output was not readable";
        return result;
    }
    result.vs_spirv_bytes = static_cast<uint32_t>(vs_spirv.size());
    result.ps_spirv_bytes = static_cast<uint32_t>(ps_spirv.size());
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));
    const auto magic = [](const std::vector<uint8_t>& data) {
        return data[0] == 0x03 && data[1] == 0x02 && data[2] == 0x23 && data[3] == 0x07;
    };
    if (!magic(vs_spirv) || !magic(ps_spirv)) {
        result.outcome = "failed";
        result.error = "SPIR-V magic is invalid";
        return result;
    }
    {
        int32_t val_code = 1;
        if (!RunTool(spirv_val,
                     "--target-env vulkan1.0 \"" +
                         platform::Utf8FromWide(vs_path.wstring()) + "\"",
                     temp_guard.path, &val_code, &result.error_detail) ||
            val_code != 0 ||
            !RunTool(spirv_val,
                     "--target-env vulkan1.0 \"" +
                         platform::Utf8FromWide(ps_path.wstring()) + "\"",
                     temp_guard.path, &val_code, &result.error_detail) ||
            val_code != 0) {
            result.outcome = "failed";
            result.error = "spirv-val rejected the SPIR-V output";
            return result;
        }
    }
    result.spirv_val_ok = true;

    const VulkanRenderResult render =
        RenderSpirv(vs_spirv, ps_spirv, vs->entry, ps->entry, validation);
    result.validation_enabled = render.validation_enabled;
    result.validation_note = render.validation_note;
    result.pipeline_created = render.pipeline_created;
    result.render_ok = render.render_ok;
    result.rendered_checksum = render.checksum;
    result.reference_available = app.reference_available;
    result.d3d11_reference_checksum = app.reference_checksum;
    result.reference_width = app.reference_width;
    result.reference_height = app.reference_height;
    if (result.reference_available && render.pixels.size() == app.reference_pixels.size() &&
        render.width == app.reference_width && render.height == app.reference_height) {
        uint32_t max_delta = 0;
        for (size_t i = 0; i + 3 < render.pixels.size(); i += 4) {
            // D3D11 reference is BGRA; Vulkan output is RGBA.
            const uint8_t expected[4] = {app.reference_pixels[i + 2],
                                         app.reference_pixels[i + 1],
                                         app.reference_pixels[i], app.reference_pixels[i + 3]};
            for (size_t channel = 0; channel < 4; ++channel) {
                const int difference =
                    static_cast<int>(render.pixels[i + channel]) - expected[channel];
                const uint32_t magnitude =
                    static_cast<uint32_t>(difference < 0 ? -difference : difference);
                if (magnitude > max_delta) max_delta = magnitude;
            }
        }
        result.comparison_ran = true;
        result.pixels_match = max_delta == 0;
        result.max_delta = max_delta;
    } else {
        result.pixels_match = false;
        result.comparison_ran = false;
        if (result.reference_available) {
            result.error_detail = "reference/render extent mismatch";
        }
    }
    result.error_detail = render.error.empty() ? result.error_detail : render.error;
    if (!present) {
        // Offscreen validation only; presentation is opt-in.
    } else if (result.pixels_match && !render.pixels.empty()) {
        std::vector<uint32_t> packed(static_cast<size_t>(kWidth) * kHeight);
        for (size_t i = 0; i < packed.size(); ++i) {
            const uint8_t* pixel = render.pixels.data() + i * 4;
            packed[i] = static_cast<uint32_t>(pixel[0]) |
                        (static_cast<uint32_t>(pixel[1]) << 8) |
                        (static_cast<uint32_t>(pixel[2]) << 16) |
                        (static_cast<uint32_t>(pixel[3]) << 24);
        }
        vk::Loader present_loader;
        std::string present_error;
        if (!present_loader.Initialize(&present_error)) {
            result.present_error = present_error;
        } else {
            vk::Instance::Options present_options;
            present_options.enable_surface = true;
            present_options.enable_validation = validation;
            present_options.enable_debug_messages = validation;
            auto present_instance =
                vk::Instance::Create(present_loader, present_options, &present_error);
            if (!present_instance) {
                result.present_error = present_error;
            } else {
                const auto gpus = present_instance->EnumerateGpus(&present_error);
                const gpu::GpuInfo* gpu = nullptr;
                for (const auto& candidate : gpus) {
                    if (candidate.usable_for_benchmark()) {
                        gpu = &candidate;
                        break;
                    }
                }
                if (gpu == nullptr) {
                    result.present_error = "no usable Vulkan GPU for presentation";
                } else {
                    present::PresentOptions present_options_data;
                    present_options_data.width = kWidth;
                    present_options_data.height = kHeight;
                    present_options_data.pixels = &packed;
                    present_options_data.enable_validation = validation;
                    present_options_data.prefer_secondary_display = true;
                    present_options_data.window_title = L"Vultra translated frame";
                    const auto present_result = present::PresentFrame(
                        present_loader, *present_instance, *gpu, present_options_data);
                    result.presented = present_result.presented;
                    result.present_readback_match = present_result.readback_match;
                    result.present_readback_supported = present_result.readback_supported;
                    result.present_api_validation_requested =
                        present_result.api_validation_requested;
                    result.present_validation_attempted = present_result.validation_attempted;
                    result.present_validated = present_result.validated;
                    result.present_checksum = present_result.readback_checksum;
                    result.present_format = present_result.format;
                    result.present_mode = present_result.present_mode;
                    result.present_window_x = present_result.window_x;
                    result.present_window_y = present_result.window_y;
                    result.present_window_width = present_result.window_width;
                    result.present_window_height = present_result.window_height;
                    result.present_error = present_result.error;
                    uint64_t reference_checksum = 0;
                    result.present_reference_checksum_match =
                        result.present_format == "B8G8R8A8_UNORM" &&
                        json::ParseHexU64(app.reference_checksum, &reference_checksum) &&
                        result.present_checksum == reference_checksum;
                }
            }
        }
    } else {
        result.present_error = "translated render did not produce comparable pixels";
    }
    const bool present_ok =
        !present || (result.presented && result.present_readback_match);
    result.success = result.app_capture_ok && result.vs_compile_ok && result.ps_compile_ok &&
                     result.spirv_val_ok && result.pipeline_created && result.render_ok &&
                     result.reference_available && result.pixels_match && present_ok;
    result.outcome = result.success
                         ? (present ? "translated-render-presented" : "translated-render-validated")
                         : "failed";
    if (!result.success && result.error.empty()) {
        if (!result.pipeline_created) {
            result.error = "Vulkan graphics pipeline creation failed";
        } else if (!result.render_ok) {
            result.error = "Vulkan offscreen render failed";
        } else if (!result.reference_available) {
            result.error = "D3D11 reference frame was not captured";
        } else if (!result.pixels_match) {
            result.error = "translated render did not match the D3D11 reference";
        } else if (present && !result.presented) {
            result.error = "translated frame was not presented";
        } else if (present && !result.present_readback_supported) {
            result.error = "presented frame readback is not supported";
        } else if (present && !result.present_readback_match) {
            result.error = "presented translated frame did not read back identically";
        } else {
            result.error = "shader probe failed";
        }
    }
    return result;
}

json::Value ShaderProbeToJson(const ShaderProbeResult& result, const std::string& build,
                              const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", result.present_requested ? "vultra_translation_render_present"
                                              : "vultra_translation_shader");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("error_detail", result.error_detail);
    root.Set("app_capture_ok", result.app_capture_ok);
    root.Set("shaders_captured", result.shaders_captured);
    root.Set("vs_dxbc_bytes", result.vs_dxbc_bytes);
    root.Set("ps_dxbc_bytes", result.ps_dxbc_bytes);
    root.Set("vs_spirv_bytes", result.vs_spirv_bytes);
    root.Set("ps_spirv_bytes", result.ps_spirv_bytes);
    root.Set("vs_dxbc_hash", result.vs_dxbc_hash);
    root.Set("ps_dxbc_hash", result.ps_dxbc_hash);
    root.Set("vs_spirv_hash", result.vs_spirv_hash);
    root.Set("ps_spirv_hash", result.ps_spirv_hash);
    root.Set("dxc_found", result.dxc_found);
    root.Set("dxc_path", result.dxc_path);
    root.Set("vs_compile_ok", result.vs_compile_ok);
    root.Set("ps_compile_ok", result.ps_compile_ok);
    root.Set("spirv_val_found", result.spirv_val_found);
    root.Set("spirv_val_ok", result.spirv_val_ok);
    root.Set("spirv_val_path", result.spirv_val_path);
    root.Set("validation_requested", result.validation_requested);
    root.Set("validation_enabled", result.validation_enabled);
    root.Set("validation_note", result.validation_note);
    root.Set("pipeline_created", result.pipeline_created);
    root.Set("render_ok", result.render_ok);
    root.Set("present_requested", result.present_requested);
    root.Set("presented", result.presented);
    root.Set("present_readback_match", result.present_readback_match);
    root.Set("present_readback_supported", result.present_readback_supported);
    root.Set("present_api_validation_requested", result.present_api_validation_requested);
    root.Set("present_validation_attempted", result.present_validation_attempted);
    root.Set("present_validated", result.present_validated);
    root.Set("present_reference_checksum_match", result.present_reference_checksum_match);
    root.Set("present_checksum", json::HexU64(result.present_checksum));
    root.Set("present_format", result.present_format);
    root.Set("present_mode", result.present_mode);
    root.Set("present_window_x", result.present_window_x);
    root.Set("present_window_y", result.present_window_y);
    root.Set("present_window_width", result.present_window_width);
    root.Set("present_window_height", result.present_window_height);
    root.Set("present_error", result.present_error);
    root.Set("pixels_match", result.pixels_match);
    root.Set("max_delta", result.max_delta);
    root.Set("comparison_ran", result.comparison_ran);
    root.Set("reference_available", result.reference_available);
    root.Set("d3d11_reference_checksum", result.d3d11_reference_checksum);
    root.Set("reference_width", result.reference_width);
    root.Set("reference_height", result.reference_height);
    root.Set("rendered_checksum", json::HexU64(result.rendered_checksum));
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("format", result.format);
    root.Set("note",
             result.present_requested
                 ? "Opt-in shader extraction/translation prototype. The standalone D3D11 app "
                   "runs through staged d3d11/dxgi/d3dcompiler proxies; the compiler proxy "
                   "captures the HLSL source and DXBC blob. The captured HLSL is compiled to "
                   "SPIR-V with dxc, validated with spirv-val, rendered offscreen on Vulkan and "
                   "compared pixel-by-pixel against the raw D3D11 reference frame. The translated "
                   "frame is then presented through Vultra's Vulkan presenter and the swapchain "
                   "readback is compared to the composed frame. This is a prototype for one "
                   "synthetic VS/PS pair and scene, not a game translation or game presentation "
                   "path."
                 : "Opt-in shader extraction/translation prototype. The standalone D3D11 app "
                   "runs through staged d3d11/dxgi/d3dcompiler proxies; the compiler proxy "
                   "captures the HLSL source and DXBC blob. The captured HLSL is compiled to "
                   "SPIR-V with dxc, validated with spirv-val, and rendered offscreen on Vulkan; "
                   "the translated render is compared pixel-by-pixel against the raw D3D11 "
                   "reference frame captured by the proxy. This is a prototype for one VS/PS pair "
                   "and one offscreen scene, not a game translation path.");
    return root;
}

std::vector<uint8_t> GameMatrixIdentityUniformData() {
    std::vector<uint8_t> data(sizeof(float) * 25 * 4, 0);
    auto* matrices = reinterpret_cast<float*>(data.data());
    for (int row = 0; row < 4; ++row) matrices[row * 4 + row] = 1.0f;
    // cb1 starts after the four cb0 vec4s; row 17 of cb1 is matrix row 0.
    for (int row = 0; row < 4; ++row) matrices[16 + (17 + row) * 4 + row] = 1.0f;
    return data;
}

GameShaderProbeResult RunGameShaderProbe(const std::string& vs_dxbc_path,
                                         const std::string& ps_dxbc_path, bool validation) {
    GameShaderProbeResult result;
    result.outcome = "game-shader-probe";
    result.validation_requested = validation;
    result.translated_vs = vs_dxbc_path.empty() ? "harness-vs" : "supplied-vs";

    std::error_code ec;
    std::filesystem::path vs_input_path;
    std::vector<uint8_t> vs_bytes;
    if (!vs_dxbc_path.empty()) {
        vs_input_path = std::filesystem::absolute(platform::WideFromUtf8(vs_dxbc_path), ec);
        result.vs_dxbc_path =
            ec ? vs_dxbc_path : platform::Utf8FromWide(vs_input_path.wstring());
        if (ec || !std::filesystem::is_regular_file(vs_input_path, ec)) {
            result.outcome = "setup-failed";
            result.error = "captured game vertex shader could not be opened";
            return result;
        }
        std::ifstream vs_input(vs_input_path, std::ios::binary);
        if (!vs_input) {
            result.outcome = "setup-failed";
            result.error = "captured game vertex shader could not be opened";
            return result;
        }
        vs_bytes.assign(std::istreambuf_iterator<char>(vs_input),
                        std::istreambuf_iterator<char>());
        if (vs_bytes.empty()) {
            result.outcome = "setup-failed";
            result.error = "captured game vertex shader is empty";
            return result;
        }
        result.vs_dxbc_bytes = static_cast<uint32_t>(vs_bytes.size());
        result.vs_dxbc_hash = HexHash(checksum::Fnv1a64(vs_bytes.data(), vs_bytes.size()));
    }

    const auto input_path =
        std::filesystem::absolute(platform::WideFromUtf8(ps_dxbc_path), ec);
    result.ps_dxbc_path =
        ec ? ps_dxbc_path : platform::Utf8FromWide(input_path.wstring());
    if (ec || !std::filesystem::is_regular_file(input_path, ec)) {
        result.outcome = "setup-failed";
        result.error = "captured game pixel shader could not be opened";
        return result;
    }

    std::ifstream shader_input(input_path, std::ios::binary);
    if (!shader_input) {
        result.outcome = "setup-failed";
        result.error = "captured game pixel shader could not be opened";
        return result;
    }
    const std::vector<uint8_t> ps_bytes{std::istreambuf_iterator<char>(shader_input),
                                        std::istreambuf_iterator<char>()};
    if (ps_bytes.empty()) {
        result.outcome = "setup-failed";
        result.error = "captured game pixel shader is empty";
        return result;
    }
    result.ps_dxbc_bytes = static_cast<uint32_t>(ps_bytes.size());
    result.ps_dxbc_hash =
        HexHash(checksum::Fnv1a64(ps_bytes.data(), ps_bytes.size()));

    const auto app = paths::ExecutableDir() / L"vultra_d3d11_app.exe";
    if (!platform::FileExists(app)) {
        result.outcome = "setup-failed";
        result.error = "vultra_d3d11_app.exe was not found beside vultra_bench.exe";
        return result;
    }

    const auto raw_path = std::filesystem::temp_directory_path() /
                          ("vultra-game-shader-" + paths::TimestampForFilename() + ".bgra");
    TempFileGuard raw_guard{raw_path};
    std::filesystem::remove(raw_path, ec);
    std::vector<std::wstring> arguments;
    if (!vs_input_path.empty()) {
        arguments.push_back(L"--dxbc-vs");
        arguments.push_back(vs_input_path.wstring());
    }
    arguments.push_back(L"--dxbc-ps");
    arguments.push_back(input_path.wstring());
    arguments.push_back(L"--raw-output");
    arguments.push_back(raw_path.wstring());
    platform::DisplayRect secondary_area;
    if (platform::SecondaryWorkArea(&secondary_area)) {
        const int x = secondary_area.x + static_cast<int>((secondary_area.width - kWidth) / 2);
        const int y = secondary_area.y + static_cast<int>((secondary_area.height - kHeight) / 2);
        arguments.push_back(L"--window-x");
        arguments.push_back(std::to_wstring(x));
        arguments.push_back(L"--window-y");
        arguments.push_back(std::to_wstring(y));
    }

    const auto process =
        platform::RunProcess(app, arguments, 30000, paths::ExecutableDir());
    if (!process.launched) {
        result.outcome = "setup-failed";
        result.error = "D3D11 reference app did not launch";
        result.error_detail = process.stderr_text;
        return result;
    }
    if (process.exit_code != 0) {
        result.outcome = "setup-failed";
        result.error = "D3D11 reference app exited " + std::to_string(process.exit_code);
        result.error_detail = process.stderr_text;
        return result;
    }

    std::vector<uint8_t> reference;
    {
        std::ifstream raw_input(raw_path, std::ios::binary);
        if (!raw_input) {
            result.outcome = "setup-failed";
            result.error = "D3D11 reference pixels were not written";
            return result;
        }
        reference.assign(std::istreambuf_iterator<char>(raw_input),
                         std::istreambuf_iterator<char>());
    }
    const size_t expected_size = static_cast<size_t>(kWidth) * kHeight * 4;
    if (reference.size() != expected_size) {
        result.outcome = "setup-failed";
        result.error = "D3D11 reference pixel buffer has the wrong size";
        result.error_detail = std::to_string(reference.size()) + " bytes";
        return result;
    }
    result.reference_available = true;
    result.width = kWidth;
    result.height = kHeight;
    result.format = "R8G8B8A8_UNORM";
    result.reference_checksum = checksum::Fnv1a64(reference.data(), reference.size());

    const auto extract_line = [&](const char* prefix) {
        const size_t begin = process.stdout_text.find(prefix);
        if (begin == std::string::npos) return std::string{};
        const size_t end = process.stdout_text.find('\n', begin);
        std::string line =
            process.stdout_text.substr(begin, end == std::string::npos ? end : end - begin);
        if (line.rfind(prefix, 0) == 0) line.erase(0, std::strlen(prefix));
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        return line;
    };
    result.d3d11_adapter = extract_line("adapter=");
    result.d3d11_feature_level = extract_line("feature=");

    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> uniform_data;
    if (!vs_bytes.empty()) {
        vs_spirv.assign(vultra::shaders::game_matrix_vert.begin(),
                        vultra::shaders::game_matrix_vert.end());
        uniform_data = GameMatrixIdentityUniformData();
    } else {
        vs_spirv.assign(vultra::shaders::game_passthrough_vert.begin(),
                        vultra::shaders::game_passthrough_vert.end());
    }
    const std::vector<uint8_t> ps_spirv(vultra::shaders::game_passthrough_frag.begin(),
                                        vultra::shaders::game_passthrough_frag.end());
    result.vs_spirv_hash = HexHash(checksum::Fnv1a64(vs_spirv.data(), vs_spirv.size()));
    result.ps_spirv_hash = HexHash(checksum::Fnv1a64(ps_spirv.data(), ps_spirv.size()));
    const VulkanRenderResult render =
        RenderSpirv(vs_spirv, ps_spirv, "main", "main", validation,
                    {0.1f, 0.2f, 0.3f, 1.0f}, uniform_data);
    result.vulkan_gpu = render.gpu_name;
    result.validation_enabled = render.validation_enabled;
    result.validation_note = render.validation_note;
    result.pipeline_created = render.pipeline_created;
    result.render_ok = render.render_ok;
    result.rendered_checksum = render.checksum;
    result.error_detail = render.error;

    if (result.reference_available && render.pixels.size() == reference.size()) {
        uint32_t max_delta = 0;
        for (size_t i = 0; i + 3 < render.pixels.size(); i += 4) {
            // D3D11 reference is BGRA; Vulkan output is RGBA.
            const uint8_t expected[4] = {reference[i + 2], reference[i + 1], reference[i],
                                         reference[i + 3]};
            for (size_t channel = 0; channel < 4; ++channel) {
                const int difference =
                    static_cast<int>(render.pixels[i + channel]) - expected[channel];
                const uint32_t magnitude =
                    static_cast<uint32_t>(difference < 0 ? -difference : difference);
                if (magnitude > max_delta) max_delta = magnitude;
            }
        }
        result.comparison_ran = true;
        result.max_delta = max_delta;
        result.pixels_match = max_delta == 0;
    } else if (result.reference_available) {
        result.error_detail = "reference/render extent mismatch";
    }

    result.success = result.reference_available && result.pipeline_created && result.render_ok &&
                     result.comparison_ran && result.pixels_match;
    if (result.outcome != "setup-failed") {
        result.outcome = result.success ? "game-shader-translated" : "failed";
    }
    if (!result.success && result.error.empty()) {
        if (!result.reference_available) {
            result.error = "captured D3D11 reference is unavailable";
        } else if (!result.pipeline_created) {
            result.error = "Vulkan pipeline creation failed";
        } else if (!result.render_ok) {
            result.error = "Vulkan render failed";
        } else if (!result.pixels_match) {
            result.error = "translated game shader did not match the D3D11 reference";
        } else {
            result.error = "game shader probe failed";
        }
    }
    return result;
}

json::Value GameShaderProbeToJson(const GameShaderProbeResult& result, const std::string& build,
                                  const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_game_shader");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("error_detail", result.error_detail);
    root.Set("translated_vs", result.translated_vs);
    root.Set("vs_dxbc_path", result.vs_dxbc_path);
    root.Set("vs_dxbc_bytes", result.vs_dxbc_bytes);
    root.Set("vs_dxbc_hash", result.vs_dxbc_hash);
    root.Set("ps_dxbc_path", result.ps_dxbc_path);
    root.Set("ps_dxbc_bytes", result.ps_dxbc_bytes);
    root.Set("ps_dxbc_hash", result.ps_dxbc_hash);
    root.Set("vs_spirv_hash", result.vs_spirv_hash);
    root.Set("ps_spirv_hash", result.ps_spirv_hash);
    root.Set("format", result.format);
    root.Set("vulkan_gpu", result.vulkan_gpu);
    root.Set("d3d11_adapter", result.d3d11_adapter);
    root.Set("d3d11_feature_level", result.d3d11_feature_level);
    root.Set("reference_available", result.reference_available);
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("reference_checksum", json::HexU64(result.reference_checksum));
    root.Set("rendered_checksum", json::HexU64(result.rendered_checksum));
    root.Set("max_delta", result.max_delta);
    root.Set("comparison_ran", result.comparison_ran);
    root.Set("pixels_match", result.pixels_match);
    root.Set("pipeline_created", result.pipeline_created);
    root.Set("render_ok", result.render_ok);
    root.Set("validation_requested", result.validation_requested);
    root.Set("validation_enabled", result.validation_enabled);
    root.Set("validation_note", result.validation_note);
    root.Set("note",
             result.translated_vs == "supplied-vs"
                 ? "Prototype real-game VS/PS translation. The supplied DXBC vertex and pixel "
                   "shaders are used unchanged in the D3D11 reference app; game_matrix.vert and "
                   "game_passthrough.frag are the hand-written Vulkan translations. D3D11 uses "
                   "POSITION/COLOR and identity CB0/CB1; both exercise the same 256x256 harness "
                   "scene and compare BGRA/RGBA pixels. A supplied control VS may change the "
                   "reference geometry; vs_dxbc_hash identifies it. The bytecode is supplied "
                   "externally and is not embedded or redistributed."
                 : "Prototype real-game pixel-shader translation. The supplied DXBC pixel shader "
                   "is used unchanged in the D3D11 reference app; game_passthrough.frag is the "
                   "hand-written Vulkan translation. The harness vertex shader emits a constant "
                   "color; both render the same fullscreen triangle and compare BGRA/RGBA pixels. "
                   "The bytecode is supplied externally and is not embedded or redistributed.");
    return root;
}

} // namespace vultra::translate
