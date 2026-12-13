#include "vultra/translate/shader_probe.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/present/presenter.hpp"
#include "vultra/translate/app_capture.hpp"
#include "vultra/translate/d3d9_shader.hpp"
#include "vultra/translate/glsl_spirv.hpp"
#include "vultra/translate/dxbc_spirv.hpp"
#include "vultra/translate/shader_manifest.hpp"
#include "vultra/vulkan/device.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"
#include "vultra_shaders_embedded.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vultra::translate {

// Defined after the render helpers; declared here so they can select a GPU.
const gpu::GpuInfo* SelectReplayGpu(const std::vector<gpu::GpuInfo>& gpus,
                                   int gpu_index, std::string* error);

namespace {

std::atomic<int> g_last_validation_enabled{-1};
std::atomic<uint32_t> g_last_validation_error_count{0};
std::atomic<bool> g_last_denorm_fallback{false};
std::string g_last_gpu_name;
std::string g_last_live_translator{"none"};
std::string g_last_live_backend_path;

void InitializeLiveRenderLog() {
    static std::once_flag once;
    std::call_once(once, [] {
        wchar_t path[MAX_PATH] = {};
        const DWORD length =
            GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_LOG", path, MAX_PATH);
        if (length > 0 && length < MAX_PATH) {
            vultra::log::Initialize(std::filesystem::path(path),
                                    vultra::log::Level::Info);
        }
    });
}

} // namespace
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
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    if (size < 0 || size > 64ll * 1024 * 1024) return false;
    stream.seekg(0, std::ios::beg);
    data->resize(static_cast<size_t>(size));
    stream.read(reinterpret_cast<char*>(data->data()), size);
    return stream.good() || stream.eof();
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
    bool denorm_fallback = false;
    std::string gpu_name;
    bool validation_enabled = false;
    uint32_t validation_error_count = 0;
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
    const std::vector<uint8_t>& uniform_data = {}, uint32_t width = kWidth,
    uint32_t height = kHeight, uint32_t vertex_count = 3,
    uint32_t instance_count = 1, uint32_t first_instance = 0,
    int gpu_index = -1, const std::vector<uint8_t>& index_data = {},
    uint32_t index_count = 0, uint32_t start_index = 0,
    int32_t base_vertex = 0,
    const std::vector<uint8_t>& indirect_args = {},
    const std::vector<uint8_t>& uniform_data1 = {},
    bool enable_translation_features = false) {
    const bool game_vertex_shader = !uniform_data.empty();
    const bool has_second_uniform = !uniform_data1.empty();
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
    instance_options.request_vulkan_1_3 = enable_translation_features;
    auto instance = vk::Instance::Create(loader, instance_options, &error);
    if (!instance) {
        result.error = error;
        return result;
    }
    if (enable_translation_features &&
        instance->api_version() < VK_API_VERSION_1_3) {
        result.error = "Vulkan 1.3 instance support is required for the external backend";
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_note = std::string(instance->validation_note());
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = nullptr;
    for (const auto& gpu : gpus) {
        if (!gpu.usable_for_benchmark()) continue;
        if (gpu_index >= 0 && gpu.index != static_cast<uint32_t>(gpu_index)) {
            continue;
        }
        selected = &gpu;
        result.gpu_name = gpu.name;
        break;
    }
    if (selected == nullptr) {
        result.error = "no usable Vulkan GPU found";
        return result;
    }
    auto device = vk::Device::Create(loader, *selected, validation, &error, false,
                                     false, false, false,
                                     enable_translation_features);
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

    std::vector<uint8_t> vs_module = vs_spirv;
    std::vector<uint8_t> ps_module = ps_spirv;
    if (enable_translation_features && !device->supports_denorm_flush_f32()) {
        bool vs_changed = false;
        bool ps_changed = false;
        if (!StripDenormFlushToZero32(&vs_module, &vs_changed) ||
            !StripDenormFlushToZero32(&ps_module, &ps_changed)) {
            result.error = "external SPIR-V denorm fix-up failed";
            return result;
        }
        if (vs_changed || ps_changed) {
            result.denorm_fallback = true;
            log::Write(log::Level::Warn, "vulkan",
                       "stripped unsupported 32-bit DenormFlushToZero from "
                       "external SPIR-V");
        }
    }

    VkShaderModule vs = device->CreateShaderModule(vs_module.data(), vs_module.size(), &error);
    VkShaderModule ps = device->CreateShaderModule(ps_module.data(), ps_module.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.error = error.empty() ? "vkCreateShaderModule failed" : error;
        if (vs) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps) fn.vkDestroyShaderModule(handle, ps, nullptr);
        return result;
    }

    auto image = device->CreateImage2D(
        width, height, kFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    auto staging = device->CreateBuffer(
        static_cast<VkDeviceSize>(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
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
    vk::BufferAllocation uniform_buffer1{};
    if (has_second_uniform) {
        uniform_buffer1 = device->CreateBuffer(
            uniform_data1.size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    vk::BufferAllocation index_buffer{};
    if (!index_data.empty() && index_count > 0) {
        index_buffer = device->CreateBuffer(
            index_data.size(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    vk::BufferAllocation indirect_buffer{};
    if (!indirect_args.empty()) {
        indirect_buffer = device->CreateBuffer(
            indirect_args.size(),
            VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    if (!image.image || !staging.buffer || !vertex_buffer.buffer ||
        !uniform_buffer.buffer ||
        (has_second_uniform && !uniform_buffer1.buffer) ||
        (!index_data.empty() && !index_buffer.buffer) ||
        (!indirect_args.empty() && !indirect_buffer.buffer)) {
        result.error = error.empty() ? "Vulkan buffer/image creation failed" : error;
        device->DestroyImage(image);
        device->DestroyBuffer(staging);
        device->DestroyBuffer(vertex_buffer);
        device->DestroyBuffer(uniform_buffer);
        device->DestroyBuffer(uniform_buffer1);
        device->DestroyBuffer(index_buffer);
        device->DestroyBuffer(indirect_buffer);
        fn.vkDestroyShaderModule(handle, vs, nullptr);
        fn.vkDestroyShaderModule(handle, ps, nullptr);
        return result;
    }
    std::memcpy(vertex_buffer.mapped, vertices.data(), vertices.size() * sizeof(float));
    std::memcpy(uniform_buffer.mapped, uniform_bytes.data(), uniform_bytes.size());
    if (uniform_buffer1.buffer) {
        std::memcpy(uniform_buffer1.mapped, uniform_data1.data(),
                    uniform_data1.size());
    }
    if (index_buffer.buffer) {
        std::memcpy(index_buffer.mapped, index_data.data(), index_data.size());
    }
    if (indirect_buffer.buffer) {
        std::memcpy(indirect_buffer.mapped, indirect_args.data(),
                    indirect_args.size());
    }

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
        device->DestroyBuffer(uniform_buffer1);
        device->DestroyBuffer(index_buffer);
        device->DestroyBuffer(indirect_buffer);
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
    framebuffer_info.width = width;
    framebuffer_info.height = height;
    framebuffer_info.layers = 1;
    vk = fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer);
    if (vk != VK_SUCCESS) {
        result.error = "vkCreateFramebuffer failed";
        destroy(); return result;
    }

    VkDescriptorSetLayoutBinding bindings[2]{};
    const uint32_t binding_count = has_second_uniform ? 2u : 1u;
    for (uint32_t i = 0; i < binding_count; ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags =
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_layout_info.bindingCount = binding_count;
    set_layout_info.pBindings = bindings;
    vk = fn.vkCreateDescriptorSetLayout(handle, &set_layout_info, nullptr, &set_layout);
    if (vk != VK_SUCCESS) {
        result.error = "vkCreateDescriptorSetLayout failed";
        destroy(); return result;
    }
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &set_layout;
    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    push_range.offset = 0;
    push_range.size = sizeof(uint32_t);
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push_range;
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
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                       has_second_uniform ? 2u : 1u};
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
        VkDescriptorBufferInfo buffer_info1{};
        VkWriteDescriptorSet writes[2]{};
        const uint32_t write_count = has_second_uniform ? 2u : 1u;
        for (uint32_t i = 0; i < write_count; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = descriptor_set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        }
        writes[0].pBufferInfo = &buffer_info;
        if (has_second_uniform) {
            buffer_info1 = {uniform_buffer1.buffer, 0, uniform_data1.size()};
            writes[1].pBufferInfo = &buffer_info1;
        }
        fn.vkUpdateDescriptorSets(handle, write_count, writes, 0, nullptr);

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
        render_begin.renderArea.extent = {width, height};
        render_begin.clearValueCount = 1;
        render_begin.pClearValues = &clear;
        fn.vkCmdBeginRenderPass(command_buffer, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
        fn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        fn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout,
                                   0, 1, &descriptor_set, 0, nullptr);
        const VkDeviceSize offset = 0;
        fn.vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertex_buffer.buffer, &offset);
        VkViewport viewport{0.0f, 0.0f, static_cast<float>(width),
                            static_cast<float>(height), 0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, {width, height}};
        fn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
        fn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
        const uint32_t base_instance = first_instance;
        fn.vkCmdPushConstants(command_buffer, pipeline_layout,
                              VK_SHADER_STAGE_VERTEX_BIT, 0,
                              sizeof(base_instance), &base_instance);
        if (index_buffer.buffer) {
            fn.vkCmdBindIndexBuffer(command_buffer, index_buffer.buffer, 0,
                                    VK_INDEX_TYPE_UINT16);
            if (indirect_buffer.buffer) {
                fn.vkCmdDrawIndexedIndirect(
                    command_buffer, indirect_buffer.buffer, 0, 1,
                    sizeof(VkDrawIndexedIndirectCommand));
            } else {
                fn.vkCmdDrawIndexed(command_buffer, index_count,
                                    instance_count, start_index, base_vertex,
                                    first_instance);
            }
        } else {
            if (indirect_buffer.buffer) {
                fn.vkCmdDrawIndirect(
                    command_buffer, indirect_buffer.buffer, 0, 1,
                    sizeof(VkDrawIndirectCommand));
            } else {
                fn.vkCmdDraw(command_buffer, vertex_count, instance_count, 0,
                             first_instance);
            }
        }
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
        copy.imageExtent = {width, height, 1};
        fn.vkCmdCopyImageToBuffer(command_buffer, image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &copy);
        fn.vkEndCommandBuffer(command_buffer);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command_buffer;
        vk = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
        if (vk != VK_SUCCESS || fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) !=
                                    VK_SUCCESS) {
            result.validation_error_count = instance->validation_error_count();
            fn.vkDestroyDescriptorPool(handle, pool, nullptr);
            device->FreeCommandBuffer(command_buffer);
            fn.vkDestroyFence(handle, fence, nullptr);
            result.error = "Vulkan submit/wait failed";
            destroy(); return result;
        }
        result.render_ok = true;
        // Capture the count on the returned object itself. The old destructor
        // guard updated only the local when the return copy was not elided.
        result.validation_error_count = instance->validation_error_count();
        const auto* pixels = static_cast<const uint8_t*>(staging.mapped);
        if (pixels != nullptr) {
            bool match = true;
            uint64_t hash = 14695981039346656037ull;
            for (uint32_t y = 0; y < height; ++y) {
                for (uint32_t x = 0; x < width; ++x) {
                    const uint8_t* pixel = pixels + (static_cast<size_t>(y) * width + x) * 4;
                    for (size_t channel = 0; channel < 4; ++channel) {
                        const int difference =
                            static_cast<int>(pixel[channel]) - kExpectedRgba[channel];
                        if (difference < -1 || difference > 1) match = false;
                    }
                }
            }
            hash = checksum::Fnv1a64(pixels, static_cast<size_t>(width) * height * 4, hash);
            result.checksum = hash;
            result.pixels_match = match;
            result.width = width;
            result.height = height;
            result.pixels.assign(pixels, pixels + static_cast<size_t>(width) * height * 4);
        } else {
            result.render_ok = false;
            result.error = "staging buffer was not mapped";
        }
        device->FreeCommandBuffer(command_buffer);
        fn.vkDestroyFence(handle, fence, nullptr);
        fn.vkDestroyDescriptorPool(handle, pool, nullptr);
    }

    destroy();
    return result;
}

struct CapturedVertexAttribute {
    uint32_t location = 0;
    uint32_t binding = 0;
    uint32_t offset = 0;
    uint32_t format = 0;
};

struct CapturedVertexBinding {
    uint32_t slot = 0;
    uint32_t stride = 0;
    uint32_t offset = 0;
    uint32_t step_rate = 0;  // 0 = per-vertex, 1 = per-instance
    std::vector<uint8_t> data;
};

struct CapturedInputElement {
    std::string semantic;
    uint32_t semantic_index = 0;
    uint32_t format = 0;
    uint32_t slot = 0;
    uint32_t offset = 0;
    uint32_t classification = 0;
};

struct CapturedDrawTarget {
    uint32_t format = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t samples = 1;
    uint32_t layers = 1;
    bool blend_enable = false;
    uint32_t write_mask = 0;
    uint32_t src_blend = 0;
    uint32_t dest_blend = 0;
    uint32_t blend_op = 0;
    uint32_t src_blend_alpha = 0;
    uint32_t dest_blend_alpha = 0;
    uint32_t blend_op_alpha = 0;
    std::vector<uint8_t> before;
    std::vector<uint8_t> after;
};

struct CapturedDrawTexture {
    uint32_t format = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mips = 1;
    uint32_t array = 1;
    uint32_t depth = 1;
    bool cube = false;
    bool arrayed = false;
    std::vector<uint8_t> data;
};

struct CapturedDrawSampler {
    uint32_t slot = 0;
    uint32_t filter = 0;
    uint32_t address_u = 0;
    uint32_t address_v = 0;
    uint32_t address_w = 0;
    uint32_t max_aniso = 0;
    float min_lod = 0.0f;
    float max_lod = 16.0f;
};

struct CapturedDrawData {
    std::string directory;
    std::string api;
    std::string draw_type;
    uint32_t draw_index = 0;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    // Non-indexed draws reuse index_count/start_index for the vertex range.
    bool indexed = true;
    // D3D primitive topology (4 triangle list, 5 triangle strip).
    uint32_t topology = 4;
    // D3D FrontCounterClockwise flag (1 = counter-clockwise is front).
    uint32_t front_ccw = 0;
    bool scissor_enabled = false;
    bool scissor_empty = false;
    // An empty viewport draws nothing.
    bool draw_empty = false;
    int32_t scissor_left = 0;
    int32_t scissor_top = 0;
    int32_t scissor_right = 0;
    int32_t scissor_bottom = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    uint32_t rtv_format = 0;
    uint32_t rtv_samples = 1;
    uint32_t rtv_layers = 1;
    uint32_t stride = 0;
    uint32_t texture_width = 0;
    uint32_t texture_height = 0;
    uint32_t texture_format = 0;
    uint32_t sampler_filter = 0;
    uint32_t address_u = 0;
    uint32_t address_v = 0;
    uint32_t address_w = 0;
    float sampler_min_lod = 0.0f;
    float sampler_max_lod = 16.0f;
    uint32_t write_mask = 0;
    uint32_t src_blend = 0;
    uint32_t dest_blend = 0;
    uint32_t blend_op = 0;
    uint32_t src_blend_alpha = 0;
    uint32_t dest_blend_alpha = 0;
    uint32_t blend_op_alpha = 0;
    uint32_t cull_mode = 1;
    bool blend_enable = false;
    float blend_factor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    std::string vs_hash;
    std::string ps_hash;
    std::vector<CapturedVertexAttribute> attributes;
    std::vector<CapturedInputElement> input_elements;
    std::vector<CapturedVertexBinding> vertex_bindings;
    std::vector<CapturedDrawTarget> targets;
    uint32_t ib_format = 0;
    std::vector<uint8_t> vertex_data;
    std::vector<uint8_t> index_data;
    std::vector<uint8_t> texture_data;
    std::vector<CapturedDrawTexture> textures;
    std::vector<CapturedDrawSampler> samplers;
    bool legacy_sampler_slot0 = false;
    std::vector<uint8_t> before;
    std::vector<uint8_t> after;
    std::array<std::vector<uint8_t>, 4> constant_buffers;
    std::vector<uint8_t> ps_constant_buffer;
    // PS constant buffers by register (slot 0 mirrors ps_constant_buffer).
    std::array<std::vector<uint8_t>, 4> ps_constant_buffers;
    bool has_depth = false;
    uint32_t depth_format = 0;
    uint32_t depth_width = 0;
    uint32_t depth_height = 0;
    uint32_t depth_samples = 1;
    uint32_t depth_func = 8;
    uint32_t depth_write = 0;
    uint32_t stencil_enable = 0;
    uint32_t stencil_read_mask = 0;
    uint32_t stencil_write_mask = 0;
    uint32_t stencil_ref = 0;
    uint32_t front_func = 8;
    uint32_t front_pass = 1;
    uint32_t front_fail = 1;
    uint32_t front_zfail = 1;
    uint32_t back_func = 8;
    uint32_t back_pass = 1;
    uint32_t back_fail = 1;
    uint32_t back_zfail = 1;
    std::vector<uint8_t> depth_before;
    std::vector<uint8_t> depth_after;
    bool has_depth_after = false;
};

struct CapturedColorDraw {
    uint32_t draw_index = 0;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    uint32_t stride = 0;
    uint32_t rtv_format = 0;
    uint32_t rtv_samples = 1;
    uint32_t cull = 1;
    uint32_t blend = 0;
    uint32_t depth = 0;
    uint32_t write_mask = 15;
    std::string vs_hash;
    std::string ps_hash;
    uint32_t width = 0;
    uint32_t height = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    std::vector<CapturedVertexAttribute> attributes;
    std::vector<uint8_t> vertex_data;
    std::vector<uint8_t> index_data;
    std::vector<uint8_t> before;
    std::vector<uint8_t> after;
};

struct CapturedApertureSpriteDraw {
    uint32_t draw_index = 0;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    uint32_t stride = 0;
    uint32_t rtv_format = 0;
    uint32_t rtv_samples = 1;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t texture_format = 0;
    uint32_t texture_width = 0;
    uint32_t texture_height = 0;
    uint32_t texture_mips = 0;
    uint32_t write_mask = 0;
    uint32_t src_blend = 0;
    uint32_t dest_blend = 0;
    uint32_t blend_op = 0;
    uint32_t src_blend_alpha = 0;
    uint32_t dest_blend_alpha = 0;
    uint32_t blend_op_alpha = 0;
    uint32_t address_u = 0;
    uint32_t address_v = 0;
    uint32_t address_w = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    std::string vs_hash;
    std::string ps_hash;
    std::vector<CapturedVertexAttribute> attributes;
    std::vector<uint8_t> vertex_data;
    std::vector<uint8_t> index_data;
    std::vector<uint8_t> texture_chain;
    std::vector<uint8_t> ps_cb;
    std::vector<uint8_t> before;
    std::vector<uint8_t> after;
};

struct CapturedDepthAttribute {
    uint32_t location = 0;
    uint32_t slot = 0;
    uint32_t offset = 0;
    uint32_t format = 0;
};

struct CapturedDepthBackgroundDraw {
    uint32_t draw_index = 0;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t rtv_format = 0;
    uint32_t rtv_samples = 1;
    uint32_t texture_format = 0;
    uint32_t texture_width = 0;
    uint32_t texture_height = 0;
    uint32_t texture_mips = 0;
    uint32_t depth_format = 0;
    uint32_t depth_width = 0;
    uint32_t depth_height = 0;
    uint32_t depth_samples = 0;
    uint32_t write_mask = 0;
    uint32_t src_blend = 0;
    uint32_t dest_blend = 0;
    uint32_t blend_op = 0;
    uint32_t src_blend_alpha = 0;
    uint32_t dest_blend_alpha = 0;
    uint32_t blend_op_alpha = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    std::string vs_hash;
    std::string ps_hash;
    std::vector<CapturedDepthAttribute> attributes;
    std::vector<CapturedVertexBinding> vertex_bindings;
    std::vector<uint8_t> index_data;
    std::vector<uint8_t> texture_chain;
    std::vector<uint8_t> depth_before;
    std::array<std::vector<uint8_t>, 4> constant_buffers;
    std::vector<uint8_t> before;
    std::vector<uint8_t> after;
};

struct CapturedAtlasTexture {
    uint32_t format = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mips = 0;
    uint32_t srv_most = 0;
    uint32_t srv_mips = 0;
    std::vector<uint8_t> chain;
};

struct CapturedAtlasTextDraw {
    uint32_t draw_index = 0;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t rtv_format = 0;
    uint32_t rtv_samples = 1;
    uint32_t stride = 0;
    uint32_t depth_format = 0;
    uint32_t depth_width = 0;
    uint32_t depth_height = 0;
    uint32_t depth_samples = 0;
    uint32_t depth_func = 0;
    uint32_t stencil_read_mask = 0;
    uint32_t stencil_write_mask = 0;
    uint32_t stencil_ref = 0;
    uint32_t sampler_filter = 0;
    uint32_t address_u = 0;
    uint32_t address_v = 0;
    uint32_t address_w = 0;
    uint32_t write_mask = 0;
    uint32_t src_blend = 0;
    uint32_t dest_blend = 0;
    uint32_t blend_op = 0;
    uint32_t src_blend_alpha = 0;
    uint32_t dest_blend_alpha = 0;
    uint32_t blend_op_alpha = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    std::string vs_hash;
    std::string ps_hash;
    std::vector<CapturedDepthAttribute> attributes;
    CapturedVertexBinding vertex_binding;
    std::vector<uint8_t> index_data;
    std::array<CapturedAtlasTexture, 2> textures;
    std::vector<uint8_t> depth_before;
    std::array<std::vector<uint8_t>, 4> constant_buffers;
    std::vector<uint8_t> before;
    std::vector<uint8_t> after;
};

struct CapturedAtlyssPreviewDraw {
    uint32_t draw_index = 0;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t rtv_format = 0;
    uint32_t rtv_samples = 1;
    uint32_t depth_format = 0;
    uint32_t depth_width = 0;
    uint32_t depth_height = 0;
    uint32_t depth_samples = 0;
    uint32_t write_mask = 0;
    uint32_t sampler_filter = 0;
    uint32_t address_u = 0;
    uint32_t address_v = 0;
    uint32_t address_w = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    std::string vs_hash;
    std::string ps_hash;
    std::vector<CapturedDepthAttribute> attributes;
    std::array<CapturedVertexBinding, 2> vertex_bindings;
    std::vector<uint8_t> index_data;
    std::array<std::vector<uint8_t>, 6> vs_cbs;
    std::array<std::vector<uint8_t>, 3> ps_cbs;
    CapturedAtlasTexture texture;
    std::vector<uint8_t> depth_before;
    std::vector<uint8_t> before;
    std::vector<uint8_t> after;
};

struct CapturedStencilClearDraw {
    uint32_t draw_index = 0;
    uint32_t vertex_count = 0;
    uint32_t start_vertex = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth_format = 0;
    uint32_t depth_width = 0;
    uint32_t depth_height = 0;
    uint32_t topology = 0;
    uint32_t scissor_enable = 0;
    uint32_t stencil_read_mask = 0;
    uint32_t stencil_write_mask = 0;
    uint32_t stencil_ref = 0;
    uint32_t stencil_read_only = 0;
    uint32_t sample_mask = 0;
    uint32_t front_func = 0;
    uint32_t front_pass = 0;
    uint32_t front_fail = 0;
    uint32_t front_zfail = 0;
    uint32_t back_func = 0;
    uint32_t back_pass = 0;
    uint32_t back_fail = 0;
    uint32_t back_zfail = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    std::string vs_hash;
    std::string ps_hash;
    std::vector<uint8_t> depth_before;
    std::vector<uint8_t> depth_after;
    std::vector<uint8_t> stencil_before;
    std::vector<uint8_t> stencil_after;
};

struct CapturedDrawRenderResult {
    bool pipeline_created = false;
    bool render_ok = false;
    bool shared_texture_ok = false;
    bool flag_texture_ok = false;
    bool gpu_checksum_ok = false;
    bool denorm_fallback = false;
    GpuChecksum gpu_checksum;
    std::string gpu_name;
    bool validation_enabled = false;
    uint32_t validation_error_count = 0;
    std::string validation_note;
    std::vector<uint8_t> pixels;
    bool depth_compare_ran = false;
    bool depth_match = false;
    uint32_t depth_mismatched_samples = 0;
    float depth_max_delta = 0.0f;
    uint64_t depth_reference_checksum = 0;
    uint64_t depth_rendered_checksum = 0;
    std::vector<uint8_t> depth_pixels;
    bool stencil_compare_ran = false;
    bool stencil_match = false;
    uint32_t stencil_mismatched_samples = 0;
    uint64_t stencil_reference_checksum = 0;
    uint64_t stencil_rendered_checksum = 0;
    std::vector<std::vector<uint8_t>> target_pixels;
    std::string error;
};

bool ReadText(const std::filesystem::path& path, std::string* text) {
    std::ifstream stream(path);
    if (!stream) return false;
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    if (size < 0 || size > 16ll * 1024 * 1024) return false;
    stream.seekg(0, std::ios::beg);
    text->resize(static_cast<size_t>(size));
    stream.read(text->data(), size);
    return stream.good() || stream.eof();
}

std::unordered_map<std::string, std::string> ParseTokens(const std::string& text) {
    std::unordered_map<std::string, std::string> values;
    std::istringstream stream(text);
    std::string token;
    while (stream >> token) {
        const auto separator = token.find('=');
        if (separator == std::string::npos) continue;
        values[token.substr(0, separator)] = token.substr(separator + 1);
    }
    return values;
}

bool ParseU32(const std::unordered_map<std::string, std::string>& values,
              const char* key, uint32_t* out) {
    const auto found = values.find(key);
    if (found == values.end()) return false;
    try {
        size_t consumed = 0;
        const unsigned long value = std::stoul(found->second, &consumed, 10);
        if (consumed != found->second.size() || value > 0xFFFFFFFFul) {
            return false;
        }
        *out = static_cast<uint32_t>(value);
    } catch (...) {
        return false;
    }
    return true;
}

bool ParseHash(const std::unordered_map<std::string, std::string>& values,
               const char* key, std::string* out) {
    const auto found = values.find(key);
    if (found == values.end()) return false;
    *out = found->second;
    return true;
}

bool ParseI32(const std::unordered_map<std::string, std::string>& values,
              const char* key, int32_t* out) {
    const auto found = values.find(key);
    if (found == values.end()) return false;
    try {
        size_t consumed = 0;
        const long value = std::stol(found->second, &consumed, 10);
        if (consumed != found->second.size()) return false;
        *out = static_cast<int32_t>(value);
    } catch (...) {
        return false;
    }
    return true;
}

bool ParseF32(const std::unordered_map<std::string, std::string>& values,
              const char* key, float* out) {
    const auto found = values.find(key);
    if (found == values.end()) return false;
    try {
        *out = std::stof(found->second);
    } catch (...) {
        return false;
    }
    return true;
}

VkFormat ToVkFormat(uint32_t dxgi_format, bool* srgb) {
    switch (dxgi_format) {
    case 10:
        *srgb = false;
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 26:
        *srgb = false;
        return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case 28:
        *srgb = false;
        return VK_FORMAT_R8G8B8A8_UNORM;
    case 29:
        *srgb = true;
        return VK_FORMAT_R8G8B8A8_SRGB;
    case 65:
        *srgb = false;
        return VK_FORMAT_A8_UNORM;
    case 71:
        *srgb = false;
        return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    case 72:
        *srgb = true;
        return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
    case 74:
        *srgb = false;
        return VK_FORMAT_BC2_UNORM_BLOCK;
    case 75:
        *srgb = true;
        return VK_FORMAT_BC2_SRGB_BLOCK;
    case 77:
        *srgb = false;
        return VK_FORMAT_BC3_UNORM_BLOCK;
    case 78:
        *srgb = true;
        return VK_FORMAT_BC3_SRGB_BLOCK;
    case 80:
        *srgb = false;
        return VK_FORMAT_BC4_UNORM_BLOCK;
    case 83:
        *srgb = false;
        return VK_FORMAT_BC5_UNORM_BLOCK;
    case 87:
        *srgb = false;
        return VK_FORMAT_B8G8R8A8_UNORM;
    case 91:
        *srgb = true;
        return VK_FORMAT_B8G8R8A8_SRGB;
    case 97:
        *srgb = false;
        return VK_FORMAT_BC7_UNORM_BLOCK;
    case 98:
        *srgb = true;
        return VK_FORMAT_BC7_SRGB_BLOCK;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

bool IsColorRenderTargetFormat(uint32_t dxgi_format) {
    return dxgi_format == 10 || dxgi_format == 26 || dxgi_format == 28 ||
           dxgi_format == 29 || dxgi_format == 87 || dxgi_format == 91;
}

// Size in bytes of one tight texture plane for a supported format.
uint32_t TextureDataSize(uint32_t dxgi_format, uint32_t width,
                         uint32_t height) {
    if (width == 0 || height == 0) return 0;
    uint32_t block_bytes = 0;
    switch (dxgi_format) {
    case 10:
        if (static_cast<uint64_t>(width) * height > 0xFFFFFFFFull / 8) return 0;
        return width * height * 8;
    case 26:
    case 28:
    case 29:
    case 87:
    case 91:
        if (static_cast<uint64_t>(width) * height > 0xFFFFFFFFull / 4) return 0;
        return width * height * 4;
    case 65:
        return width * height;
    case 71:
    case 72:
    case 80:
        block_bytes = 8;
        break;
    case 74:
    case 75:
    case 77:
    case 78:
    case 83:
    case 97:
    case 98:
        block_bytes = 16;
        break;
    default:
        return 0;
    }
    const uint64_t blocks_x = (static_cast<uint64_t>(width) + 3) / 4;
    const uint64_t blocks_y = (static_cast<uint64_t>(height) + 3) / 4;
    const uint64_t size = blocks_x * blocks_y * block_bytes;
    return size > 0xFFFFFFFFull ? 0 : static_cast<uint32_t>(size);
}

// Total bytes of a full mip chain (each mip tightly packed).
uint32_t MipChainSize(uint32_t dxgi_format, uint32_t width, uint32_t height,
                      uint32_t mips) {
    if (mips == 0 || mips > 16) return 0;
    uint64_t total = 0;
    for (uint32_t mip = 0; mip < mips; ++mip) {
        const uint32_t mip_width = (std::max)(1u, width >> mip);
        const uint32_t mip_height = (std::max)(1u, height >> mip);
        const uint32_t plane = TextureDataSize(dxgi_format, mip_width, mip_height);
        if (plane == 0) return 0;
        total += plane;
    }
    return total > 0xFFFFFFFFull ? 0 : static_cast<uint32_t>(total);
}

bool IsUnsafeCaptureFilename(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return true;
    if (name.find('\\') != std::string::npos ||
        name.find('/') != std::string::npos ||
        name.find(':') != std::string::npos ||
        name.find_first_of("*?<>|") != std::string::npos) {
        return true;
    }
    if (name.back() == '.' || name.back() == ' ') return true;
    const size_t dot = name.find('.');
    std::string stem = dot == std::string::npos ? name : name.substr(0, dot);
    for (char& ch : stem) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") {
        return true;
    }
    if (stem.size() == 4 &&
        (stem.compare(0, 3, "COM") == 0 || stem.compare(0, 3, "LPT") == 0) &&
        stem[3] >= '1' && stem[3] <= '9') {
        return true;
    }
    return false;
}

bool ToVkVertexFormat(uint32_t dxgi_format, uint32_t location, VkFormat* format) {
    (void)location;
    switch (dxgi_format) {
    case 2:
        *format = VK_FORMAT_R32G32B32A32_SFLOAT;
        return true;
    case 6:
        *format = VK_FORMAT_R32G32B32_SFLOAT;
        return true;
    case 10:
        *format = VK_FORMAT_R16G16B16A16_SFLOAT;
        return true;
    case 11:
        *format = VK_FORMAT_R16G16B16A16_UNORM;
        return true;
    case 16:
        *format = VK_FORMAT_R32G32_SFLOAT;
        return true;
    case 17:
        *format = VK_FORMAT_R32G32_UINT;
        return true;
    case 28:
        *format = VK_FORMAT_R8G8B8A8_UNORM;
        return true;
    case 34:
        *format = VK_FORMAT_R16G16_SFLOAT;
        return true;
    case 35:
        *format = VK_FORMAT_R16G16_UNORM;
        return true;
    case 41:
        *format = VK_FORMAT_R32_SFLOAT;
        return true;
    case 42:
        *format = VK_FORMAT_R32_UINT;
        return true;
    case 57:
        *format = VK_FORMAT_R16_UINT;
        return true;
    default:
        return false;
    }
}

VkBlendFactor ToVkBlend(uint32_t blend) {
    switch (blend) {
    case 1: return VK_BLEND_FACTOR_ZERO;
    case 2: return VK_BLEND_FACTOR_ONE;
    case 3: return VK_BLEND_FACTOR_SRC_COLOR;
    case 4: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 5: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 6: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 7: return VK_BLEND_FACTOR_DST_ALPHA;
    case 8: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 9: return VK_BLEND_FACTOR_DST_COLOR;
    case 10: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 11: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case 14: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case 15: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case 16: return VK_BLEND_FACTOR_SRC1_COLOR;
    case 17: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case 18: return VK_BLEND_FACTOR_SRC1_ALPHA;
    case 19: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    default: return VK_BLEND_FACTOR_MAX_ENUM;
    }
}

VkBlendOp ToVkBlendOp(uint32_t op) {
    switch (op) {
    case 2: return VK_BLEND_OP_SUBTRACT;
    case 3: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case 4: return VK_BLEND_OP_MIN;
    case 5: return VK_BLEND_OP_MAX;
    case 1: return VK_BLEND_OP_ADD;
    default: return VK_BLEND_OP_MAX_ENUM;
    }
}

VkSamplerAddressMode ToVkAddress(uint32_t mode) {
    switch (mode) {
    case 2: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case 3: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case 4: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case 5: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
    default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

bool SemanticIs(const std::string& value, const char* expected) {
    return _stricmp(value.c_str(), expected) == 0;
}

// Splits a D3D semantic name such as "TEXCOORD1" into "TEXCOORD" and 1.
bool ParseSemanticName(const std::string& name, std::string* semantic,
                       uint32_t* index) {
    size_t end = name.size();
    while (end > 0 && name[end - 1] >= '0' && name[end - 1] <= '9') --end;
    if (end == 0) return false;
    *semantic = name.substr(0, end);
    uint32_t value = 0;
    for (size_t i = end; i < name.size(); ++i) {
        value = value * 10 + static_cast<uint32_t>(name[i] - '0');
        if (value > 99) return false;
    }
    *index = value;
    return true;
}

bool SafeCaptureFile(const std::string& file, const char* prefix) {
    return !file.empty() && file.rfind(prefix, 0) == 0 &&
           file.find("..") == std::string::npos &&
           file.find(':') == std::string::npos &&
           file.find('\\') == std::string::npos &&
           file.find('/') == std::string::npos;
}

bool LoadCapturedDraw(const std::string& directory, CapturedDrawData* draw, std::string* error) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "manifest.txt is missing";
        return false;
    }
    const auto values = ParseTokens(manifest);
    if (!ParseU32(values, "draw_index", &draw->draw_index) ||
        !ParseU32(values, "index_count", &draw->index_count) ||
        !ParseU32(values, "start_index", &draw->start_index) ||
        !ParseU32(values, "stride", &draw->stride) ||
        !ParseU32(values, "rtv_format", &draw->rtv_format) ||
        !ParseU32(values, "rtv_width", &draw->width) ||
        !ParseU32(values, "rtv_height", &draw->height) ||
        !ParseU32(values, "texture_width", &draw->texture_width) ||
        !ParseU32(values, "texture_height", &draw->texture_height) ||
        !ParseU32(values, "texture_format", &draw->texture_format) ||
        !ParseU32(values, "sampler_filter", &draw->sampler_filter) ||
        !ParseU32(values, "address_u", &draw->address_u) ||
        !ParseU32(values, "address_v", &draw->address_v) ||
        !ParseU32(values, "address_w", &draw->address_w) ||
        !ParseU32(values, "write_mask", &draw->write_mask)) {
        *error = "manifest.txt is missing required draw fields";
        return false;
    }
    // An unbound sampler slot is accepted: the descriptor is only read if the
    // shader samples, and the captured filter/addressing fields still describe
    // the state D3D would have used.
    uint32_t sampler_ok = 0;
    ParseU32(values, "sampler_ok", &sampler_ok);
    const auto type = values.find("type");
    if (type != values.end()) draw->draw_type = type->second;
    const auto api = values.find("api");
    if (api != values.end()) draw->api = api->second;
    ParseU32(values, "rtv_samples", &draw->rtv_samples);
    draw->indexed = draw->draw_type == "DrawIndexed";
    if (draw->draw_type != "DrawIndexed" && draw->draw_type != "Draw") {
        *error = "only Draw and DrawIndexed captures are supported";
        return false;
    }
    if (!draw->indexed) {
        // Non-indexed draws carry vertex_count/start_vertex instead.
        uint32_t vertex_count = 0;
        uint32_t start_vertex = 0;
        if (!ParseU32(values, "vertex_count", &vertex_count) ||
            !ParseU32(values, "start_vertex", &start_vertex) || vertex_count == 0) {
            *error = "manifest.txt is missing the non-indexed vertex range";
            return false;
        }
        draw->index_count = vertex_count;
        draw->start_index = start_vertex;
    }
    uint32_t topology = 0;
    uint32_t ib_format = 0;
    uint32_t depth = 0;
    uint32_t depth_write = 0;
    uint32_t depth_func = 0;
    uint32_t fill = 0;
    if (!ParseU32(values, "topology", &topology) || !ParseU32(values, "ib_format", &ib_format) ||
        !ParseU32(values, "depth", &depth) || !ParseU32(values, "depth_write", &depth_write) ||
        !ParseU32(values, "depth_func", &depth_func) || !ParseU32(values, "fill", &fill)) {
        *error = "manifest.txt is missing topology/depth/raster state";
        return false;
    }
    if (topology != 4 && topology != 5) {
        *error = "only triangle-list and triangle-strip captures are supported";
        return false;
    }
    draw->topology = topology;
    if (draw->indexed) {
        if (ib_format != 57 && ib_format != 42) {
            *error = "only R16_UINT and R32_UINT index buffers are supported";
            return false;
        }
        draw->ib_format = ib_format;
    }
    if (fill != 3) {
        *error = "only solid-fill captures are supported";
        return false;
    }
    if (depth_func < 1 || depth_func > 8) {
        *error = "captured depth comparison is not supported";
        return false;
    }
    draw->depth_func = depth_func;
    draw->depth_write = depth_write;
    draw->has_depth = depth != 0;
    if (draw->has_depth) {
        uint32_t dsv_ok = 0;
        const bool has_depth_fields =
            ParseU32(values, "depth_format", &draw->depth_format) &&
            ParseU32(values, "depth_width", &draw->depth_width) &&
            ParseU32(values, "depth_height", &draw->depth_height) &&
            ParseU32(values, "depth_samples", &draw->depth_samples);
        ParseU32(values, "dsv_ok", &dsv_ok);
        if (!has_depth_fields || dsv_ok == 0) {
            // The attachment was not captured. A GREATER_EQUAL-style test
            // could reject fragments, so it fails closed; an ALWAYS test
            // admits every fragment and the color result is unaffected by the
            // missing depth buffer (writes included), so it replays without
            // depth.
            if (depth_func != 8) {
                *error = "depth-tested capture has no captured depth attachment";
                return false;
            }
            draw->has_depth = false;
        } else if (draw->depth_format != 20 || draw->depth_samples != 1 ||
                   draw->depth_width == 0 || draw->depth_height == 0) {
            *error = "only single-sample D32_FLOAT_S8X24 depth captures are supported";
            return false;
        }
    }
    uint32_t stencil = 0;
    uint32_t front_func = 8;
    uint32_t back_func = 8;
    uint32_t front_pass = 1;
    uint32_t front_fail = 1;
    uint32_t front_zfail = 1;
    uint32_t back_pass = 1;
    uint32_t back_fail = 1;
    uint32_t back_zfail = 1;
    uint32_t stencil_read = 0;
    uint32_t stencil_write = 0;
    uint32_t stencil_ref = 0;
    ParseU32(values, "stencil", &stencil);
    ParseU32(values, "stencil_read", &stencil_read);
    ParseU32(values, "stencil_write", &stencil_write);
    ParseU32(values, "stencil_ref", &stencil_ref);
    if (stencil != 0) {
        if (!ParseU32(values, "front_func", &front_func) ||
            !ParseU32(values, "back_func", &back_func) ||
            !ParseU32(values, "front_pass", &front_pass) ||
            !ParseU32(values, "front_fail", &front_fail) ||
            !ParseU32(values, "front_zfail", &front_zfail) ||
            !ParseU32(values, "back_pass", &back_pass) ||
            !ParseU32(values, "back_fail", &back_fail) ||
            !ParseU32(values, "back_zfail", &back_zfail)) {
            *error = "manifest.txt is missing stencil state fields";
            return false;
        }
        const auto valid_compare = [](uint32_t op) { return op >= 1 && op <= 8; };
        const auto valid_op = [](uint32_t op) { return op >= 1 && op <= 8; };
        if (!valid_compare(front_func) || !valid_compare(back_func) ||
            !valid_op(front_pass) || !valid_op(front_fail) ||
            !valid_op(front_zfail) || !valid_op(back_pass) ||
            !valid_op(back_fail) || !valid_op(back_zfail)) {
            *error = "captured stencil state is not supported";
            return false;
        }
    }
    draw->stencil_enable = stencil;
    if (stencil != 0 && !draw->has_depth) {
        *error = "stencil state requires a captured depth-stencil attachment";
        return false;
    }
    draw->stencil_read_mask = stencil_read;
    draw->stencil_write_mask = stencil_write;
    draw->stencil_ref = stencil_ref;
    draw->front_func = front_func;
    draw->front_pass = front_pass;
    draw->front_fail = front_fail;
    draw->front_zfail = front_zfail;
    draw->back_func = back_func;
    draw->back_pass = back_pass;
    draw->back_fail = back_fail;
    draw->back_zfail = back_zfail;
    const auto viewport = values.find("viewport");
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &draw->viewport_x,
                 &draw->viewport_y, &draw->viewport_width,
                 &draw->viewport_height) != 4 ||
        draw->viewport_width < 0.0f || draw->viewport_height < 0.0f) {
        *error = "manifest.txt has an invalid viewport";
        return false;
    }
    draw->draw_empty =
        draw->viewport_width == 0.0f || draw->viewport_height == 0.0f;
    ParseI32(values, "base_vertex", &draw->base_vertex);
    uint32_t blend = 0;
    ParseU32(values, "blend", &blend);
    draw->blend_enable = blend != 0;
    if (!ParseU32(values, "src_blend", &draw->src_blend) ||
        !ParseU32(values, "dest_blend", &draw->dest_blend) ||
        !ParseU32(values, "blend_op", &draw->blend_op) ||
        !ParseU32(values, "src_blend_alpha", &draw->src_blend_alpha) ||
        !ParseU32(values, "dest_blend_alpha", &draw->dest_blend_alpha) ||
        !ParseU32(values, "blend_op_alpha", &draw->blend_op_alpha) ||
        !ParseU32(values, "cull", &draw->cull_mode)) {
        *error = "manifest.txt is missing blend/raster state";
        return false;
    }
    const auto blend_factor = values.find("blend_factor");
    if (blend_factor != values.end()) {
        sscanf_s(blend_factor->second.c_str(), "%f,%f,%f,%f", &draw->blend_factor[0],
                 &draw->blend_factor[1], &draw->blend_factor[2], &draw->blend_factor[3]);
    }
    uint32_t rtv_count = 1;
    uint32_t independent_blend = 0;
    uint32_t sample_mask = 0xFFFFFFFFu;
    uint32_t scissor = 0;
    uint32_t depth_bias = 0;
    float slope_bias = 0.0f;
    float bias_clamp = 0.0f;
    uint32_t depth_read_only = 0;
    uint32_t depth_mip_slice = 0;
    std::array<uint32_t, 4> rtv_ok_slots = {1, 0, 0, 0};
    ParseU32(values, "rtv_count", &rtv_count);
    ParseU32(values, "rtv1_ok", &rtv_ok_slots[1]);
    ParseU32(values, "rtv2_ok", &rtv_ok_slots[2]);
    ParseU32(values, "rtv3_ok", &rtv_ok_slots[3]);
    ParseU32(values, "independent_blend", &independent_blend);
    ParseU32(values, "sample_mask", &sample_mask);
    ParseU32(values, "scissor", &scissor);
    ParseU32(values, "depth_bias", &depth_bias);
    ParseF32(values, "slope_bias", &slope_bias);
    ParseF32(values, "bias_clamp", &bias_clamp);
    ParseU32(values, "depth_read_only", &depth_read_only);
    ParseU32(values, "depth_mip_slice", &depth_mip_slice);
    if (draw->rtv_samples != 1) {
        *error = "multisampled render targets are not supported";
        return false;
    }
    if (rtv_count < 1 || rtv_count > 4) {
        *error = "only one to four render targets are supported";
        return false;
    }
    for (uint32_t slot = 0; slot < 4; ++slot) {
        const bool expected_ok = slot < rtv_count;
        if ((rtv_ok_slots[slot] != 0) != expected_ok) {
            *error = "rtv_count disagrees with the captured render-target slots";
            return false;
        }
    }
    if (independent_blend != 0 && rtv_count > 2) {
        *error = "independent blend state for targets 2-3 is not captured";
        return false;
    }
    if (sample_mask != 0xFFFFFFFFu) {
        *error = "sample-mask captures are not supported";
        return false;
    }
    if (scissor != 0) {
        const auto rect = values.find("scissor_rect");
        if (rect == values.end() ||
            sscanf_s(rect->second.c_str(), "%d,%d,%d,%d", &draw->scissor_left,
                     &draw->scissor_top, &draw->scissor_right,
                     &draw->scissor_bottom) != 4) {
            *error = "scissor-enabled capture has an invalid scissor rect";
            return false;
        }
        // D3D clamps the scissor to the render target; an empty rect draws
        // nothing, which the replay honours by skipping the draw.
        draw->scissor_left = (std::max)(draw->scissor_left, 0);
        draw->scissor_top = (std::max)(draw->scissor_top, 0);
        draw->scissor_right = (std::min)(draw->scissor_right,
                                        static_cast<int32_t>(draw->width));
        draw->scissor_bottom = (std::min)(draw->scissor_bottom,
                                         static_cast<int32_t>(draw->height));
        // An empty rect is D3D's default when the scissor test is off, so it
        // is treated as no scissor rather than as "draws nothing".
        const bool empty = draw->scissor_right <= draw->scissor_left ||
                           draw->scissor_bottom <= draw->scissor_top;
        draw->scissor_enabled = !empty;
    }
    if (depth_bias != 0 || slope_bias != 0.0f || bias_clamp != 0.0f) {
        *error = "depth-bias captures are not supported";
        return false;
    }
    if (depth_read_only != 0 || depth_mip_slice != 0) {
        *error = "depth read-only or mip-slice captures are not supported";
        return false;
    }
    if (draw->cull_mode > 3) {
        *error = "captured cull mode is not supported";
        return false;
    }
    {
        uint32_t front_ccw = 0;
        ParseU32(values, "front_ccw", &front_ccw);
        draw->front_ccw = front_ccw;
    }
    const auto validate_sampler_state =
        [](uint32_t filter, uint32_t address_u, uint32_t address_v,
           uint32_t address_w, float /*min_lod*/, float /*max_lod*/,
           std::string* error) {
            if (address_u == 4 || address_v == 4 || address_w == 4) {
                *error = "border-address samplers are not supported";
                return false;
            }
            if ((filter & 0x80u) != 0) {
                *error = "comparison samplers are not supported";
                return false;
            }
            const uint32_t base_filter = filter & 0x3fu;
            if (base_filter != 0 && base_filter != 1 && base_filter != 4 &&
                base_filter != 5 && base_filter != 16 && base_filter != 17 &&
                base_filter != 20 && base_filter != 21) {
                *error = "sampler filter mode is not supported";
                return false;
            }
            return true;
        };
    if (!ParseF32(values, "min_lod", &draw->sampler_min_lod) ||
        !ParseF32(values, "max_lod", &draw->sampler_max_lod)) {
        *error = "manifest.txt is missing sampler LOD limits";
        return false;
    }
    if (!validate_sampler_state(draw->sampler_filter, draw->address_u,
                                draw->address_v, draw->address_w,
                                draw->sampler_min_lod,
                                draw->sampler_max_lod, error)) {
        return false;
    }
    draw->samplers.clear();
    draw->legacy_sampler_slot0 = false;
    std::string sampler_slots_text;
    if (ReadText(root / "sampler_slots.txt", &sampler_slots_text)) {
        std::istringstream sampler_stream(sampler_slots_text);
        std::string sampler_line;
        while (std::getline(sampler_stream, sampler_line)) {
            const auto tokens = ParseTokens(sampler_line);
            if (tokens.find("slot") == tokens.end()) continue;
            uint32_t slot = 0;
            uint32_t ok = 0;
            if (!ParseU32(tokens, "slot", &slot) ||
                !ParseU32(tokens, "ok", &ok) || slot > 7) {
                *error = "sampler_slots.txt has a malformed slot line";
                return false;
            }
            if (ok == 0) continue;
            CapturedDrawSampler sampler;
            sampler.slot = slot;
            uint32_t comparison = 0;
            uint32_t border = 0;
            if (!ParseU32(tokens, "filter", &sampler.filter) ||
                !ParseU32(tokens, "address_u", &sampler.address_u) ||
                !ParseU32(tokens, "address_v", &sampler.address_v) ||
                !ParseU32(tokens, "address_w", &sampler.address_w) ||
                !ParseU32(tokens, "max_aniso", &sampler.max_aniso) ||
                !ParseF32(tokens, "min_lod", &sampler.min_lod) ||
                !ParseF32(tokens, "max_lod", &sampler.max_lod) ||
                !ParseU32(tokens, "comparison", &comparison) ||
                !ParseU32(tokens, "border", &border)) {
                *error = "sampler_slots.txt is missing sampler fields";
                return false;
            }
            (void)comparison;
            (void)border;
            if (!validate_sampler_state(sampler.filter, sampler.address_u,
                                        sampler.address_v, sampler.address_w,
                                        sampler.min_lod, sampler.max_lod,
                                        error)) {
                return false;
            }
            for (const auto& existing : draw->samplers) {
                if (existing.slot == sampler.slot) {
                    *error = "sampler_slots.txt repeats a slot";
                    return false;
                }
            }
            draw->samplers.push_back(sampler);
        }
        std::sort(draw->samplers.begin(), draw->samplers.end(),
                  [](const CapturedDrawSampler& a, const CapturedDrawSampler& b) {
                      return a.slot < b.slot;
                  });
    }
    if (draw->samplers.empty()) {
        // Older captures record only PS sampler slot 0; every sampler register
        // then reuses it (the pre-slot-capture behavior) and the report says so.
        draw->legacy_sampler_slot0 = true;
        draw->samplers.push_back({0, draw->sampler_filter, draw->address_u,
                                  draw->address_v, draw->address_w, 0,
                                  draw->sampler_min_lod, draw->sampler_max_lod});
    }
    if (!ParseHash(values, "vs", &draw->vs_hash) || !ParseHash(values, "ps", &draw->ps_hash)) {
        *error = "manifest.txt is missing shader hashes";
        return false;
    }

    std::string layout_text;
    if (!ReadText(root / "input_layout.txt", &layout_text)) {
        *error = "input_layout.txt is missing";
        return false;
    }
    std::istringstream layout_stream(layout_text);
    std::string line;
    while (std::getline(layout_stream, line)) {
        const auto element = ParseTokens(line);
        const auto semantic = element.find("semantic");
        if (semantic == element.end()) continue;
        uint32_t index = 0;
        uint32_t format = 0;
        uint32_t offset = 0;
        uint32_t slot = 0;
        uint32_t classification = 0;
        ParseU32(element, "semantic_index", &index);
        ParseU32(element, "format", &format);
        ParseU32(element, "offset", &offset);
        ParseU32(element, "slot", &slot);
        ParseU32(element, "classification", &classification);
        draw->input_elements.push_back(
            {semantic->second, index, format, slot, offset, classification});
        uint32_t location = 0xffffffffu;
        if (SemanticIs(semantic->second, "POSITION") && index == 0) location = 0;
        if (SemanticIs(semantic->second, "COLOR") && index == 0) location = 1;
        if (SemanticIs(semantic->second, "TEXCOORD") && index == 0) location = 2;
        if (SemanticIs(semantic->second, "TEXCOORD") && index == 1) location = 3;
        if (location != 0xffffffffu) {
            if (slot != 0 || classification != 0) {
                // Other slots are mapped to VS inputs by the external path
                // from input_elements; the legacy layout only uses slot 0.
                continue;
            }
            draw->attributes.push_back({location, 0, offset, format});
        }
    }
    if (draw->attributes.size() > 4) {
        *error = "input layout maps more than four attributes";
        return false;
    }

    // A draw whose vertex shader generates vertices (SV_VertexID) has no
    // vertex buffer, so vb.bin is optional.
    ReadFile(root / "vb.bin", &draw->vertex_data);
    if (!ReadFile(root / "rtv_before.bin", &draw->before) ||
        !ReadFile(root / "rtv_after.bin", &draw->after)) {
        *error = "captured draw binaries are missing";
        return false;
    }
    // A draw with no bound SRV has no texture.bin.
    ReadFile(root / "texture.bin", &draw->texture_data);
    if (draw->indexed && !ReadFile(root / "ib.bin", &draw->index_data)) {
        *error = "captured draw binaries are missing";
        return false;
    }
    const uint32_t rtv_bytes_per_pixel = draw->rtv_format == 10 ? 8u : 4u;
    ParseU32(values, "rtv_layers", &draw->rtv_layers);
    if (draw->rtv_layers == 0) draw->rtv_layers = 1;
    if (draw->width == 0 || draw->height == 0 ||
        draw->before.size() != static_cast<size_t>(draw->width) * draw->height *
                                     rtv_bytes_per_pixel * draw->rtv_layers ||
        draw->after.size() != draw->before.size()) {
        *error = "RTV dimensions do not match the captured buffers";
        return false;
    }
    draw->targets.clear();
    {
        CapturedDrawTarget slot0;
        slot0.format = draw->rtv_format;
        slot0.width = draw->width;
        slot0.height = draw->height;
        slot0.samples = draw->rtv_samples;
        slot0.layers = draw->rtv_layers;
        slot0.blend_enable = draw->blend_enable;
        slot0.write_mask = draw->write_mask;
        slot0.src_blend = draw->src_blend;
        slot0.dest_blend = draw->dest_blend;
        slot0.blend_op = draw->blend_op;
        slot0.src_blend_alpha = draw->src_blend_alpha;
        slot0.dest_blend_alpha = draw->dest_blend_alpha;
        slot0.blend_op_alpha = draw->blend_op_alpha;
        slot0.before = draw->before;
        slot0.after = draw->after;
        draw->targets.push_back(std::move(slot0));
    }
    for (uint32_t slot = 1; slot < rtv_count; ++slot) {
        const std::string prefix = "rtv" + std::to_string(slot) + "_";
        CapturedDrawTarget target;
        target.samples = draw->rtv_samples;
        ParseU32(values, (prefix + "format").c_str(), &target.format);
        ParseU32(values, (prefix + "width").c_str(), &target.width);
        ParseU32(values, (prefix + "height").c_str(), &target.height);
        if (!IsColorRenderTargetFormat(target.format) ||
            target.format != draw->rtv_format ||
            target.width != draw->width || target.height != draw->height) {
            *error = "render target " + std::to_string(slot) +
                     " has an unsupported or mismatched format/extent";
            return false;
        }
        if (!ReadFile(root / ("rtv" + std::to_string(slot) + "_before.bin"),
                      &target.before) ||
            !ReadFile(root / ("rtv" + std::to_string(slot) + "_after.bin"),
                      &target.after) ||
            target.before.size() != draw->before.size() ||
            target.after.size() != target.before.size()) {
            *error = "render target " + std::to_string(slot) +
                     " binaries are missing or have the wrong size";
            return false;
        }
        if (independent_blend != 0 && slot == 1) {
            uint32_t blend1 = 0;
            uint32_t write_mask1 = 0;
            uint32_t src_blend1 = 0;
            uint32_t dest_blend1 = 0;
            uint32_t blend_op1 = 0;
            uint32_t src_alpha1 = 0;
            uint32_t dest_alpha1 = 0;
            uint32_t op_alpha1 = 0;
            if (!ParseU32(values, "blend1", &blend1) ||
                !ParseU32(values, "write_mask1", &write_mask1) ||
                !ParseU32(values, "src_blend1", &src_blend1) ||
                !ParseU32(values, "dest_blend1", &dest_blend1) ||
                !ParseU32(values, "blend_op1", &blend_op1) ||
                !ParseU32(values, "src_blend_alpha1", &src_alpha1) ||
                !ParseU32(values, "dest_blend_alpha1", &dest_alpha1) ||
                !ParseU32(values, "blend_op_alpha1", &op_alpha1)) {
                *error = "manifest.txt is missing blend state for target 1";
                return false;
            }
            target.blend_enable = blend1 != 0;
            target.write_mask = write_mask1;
            target.src_blend = src_blend1;
            target.dest_blend = dest_blend1;
            target.blend_op = blend_op1;
            target.src_blend_alpha = src_alpha1;
            target.dest_blend_alpha = dest_alpha1;
            target.blend_op_alpha = op_alpha1;
        } else {
            // With independent blending disabled every target uses slot 0's
            // state (D3D11 semantics).
            target.blend_enable = draw->blend_enable;
            target.write_mask = draw->write_mask;
            target.src_blend = draw->src_blend;
            target.dest_blend = draw->dest_blend;
            target.blend_op = draw->blend_op;
            target.src_blend_alpha = draw->src_blend_alpha;
            target.dest_blend_alpha = draw->dest_blend_alpha;
            target.blend_op_alpha = draw->blend_op_alpha;
        }
        draw->targets.push_back(std::move(target));
    }
    const bool has_vertex_buffer = !draw->vertex_data.empty();
    if (draw->index_count == 0 ||
        (has_vertex_buffer &&
         (draw->stride == 0 ||
          draw->vertex_data.size() < static_cast<size_t>(draw->stride)))) {
        *error = "captured geometry is incomplete";
        return false;
    }
    uint32_t max_index = 0;
    if (draw->indexed) {
        const uint32_t index_stride = draw->ib_format == 42 ? 4u : 2u;
        if (draw->index_data.size() <
            (static_cast<size_t>(draw->start_index) + draw->index_count) *
                index_stride) {
            *error = "captured index data is shorter than the draw range";
            return false;
        }
        for (uint32_t i = 0; i < draw->index_count; ++i) {
            const size_t position =
                (static_cast<size_t>(draw->start_index) + i) * index_stride;
            uint32_t index = 0;
            if (index_stride == 4) {
                std::memcpy(&index, draw->index_data.data() + position, 4);
            } else {
                uint16_t short_index = 0;
                std::memcpy(&short_index, draw->index_data.data() + position, 2);
                index = short_index;
            }
            if (index > max_index) max_index = index;
        }
    } else {
        if (draw->index_count == 0) {
            *error = "captured vertex range is empty";
            return false;
        }
        max_index = draw->start_index + draw->index_count - 1;
    }
    const int64_t highest_vertex =
        static_cast<int64_t>(draw->base_vertex) + static_cast<int64_t>(max_index);
    if (highest_vertex < 0 ||
        (static_cast<uint64_t>(highest_vertex) + 1) * draw->stride >
            draw->vertex_data.size()) {
        *error = "captured vertex data does not cover the indexed draw";
        return false;
    }
    std::string vb_slots_text;
    if (ReadText(root / "vb_slots.txt", &vb_slots_text)) {
        std::istringstream vb_stream(vb_slots_text);
        std::string vb_line;
        while (std::getline(vb_stream, vb_line)) {
            const auto tokens = ParseTokens(vb_line);
            if (tokens.find("slot") == tokens.end()) continue;
            CapturedVertexBinding binding;
            uint32_t bytes = 0;
            if (!ParseU32(tokens, "slot", &binding.slot) ||
                !ParseU32(tokens, "stride", &binding.stride) ||
                !ParseU32(tokens, "offset", &binding.offset) ||
                !ParseU32(tokens, "bytes", &bytes)) {
                *error = "vb_slots.txt has a malformed slot line";
                return false;
            }
            const auto file = tokens.find("file");
            if (file == tokens.end() ||
                IsUnsafeCaptureFilename(file->second)) {
                *error = "vb_slots.txt has an unsafe slot file";
                return false;
            }
            // Stride 0 is legal (constant data for every vertex) but then
            // the offset must be 0; otherwise the slot must start inside it.
            if (binding.slot > 15 ||
                (binding.stride == 0 ? binding.offset != 0
                                     : binding.offset >= bytes)) {
                *error = "vb_slots.txt has an unsupported slot";
                return false;
            }
            for (const auto& existing : draw->vertex_bindings) {
                if (existing.slot == binding.slot) {
                    *error = "vb_slots.txt repeats a slot";
                    return false;
                }
            }
            if (!ReadFile(root / platform::WideFromUtf8(file->second),
                          &binding.data) ||
                binding.data.size() != bytes) {
                *error = "vb slot file is missing or has the wrong size";
                return false;
            }
            draw->vertex_bindings.push_back(std::move(binding));
        }
        std::sort(draw->vertex_bindings.begin(), draw->vertex_bindings.end(),
                  [](const CapturedVertexBinding& a,
                     const CapturedVertexBinding& b) {
                      return a.slot < b.slot;
                  });
        if (draw->vertex_bindings.empty() && has_vertex_buffer) {
            *error = "vb_slots.txt lists no usable slots";
            return false;
        }
        if (!draw->vertex_bindings.empty() &&
            draw->vertex_bindings[0].slot == 0 &&
            draw->vertex_bindings[0].stride != draw->stride) {
            *error = "vb_slots.txt disagrees with the manifest stride";
            return false;
        }
        for (const auto& element : draw->input_elements) {
            bool found = false;
            for (const auto& binding : draw->vertex_bindings) {
                if (binding.slot == element.slot) found = true;
            }
            if (!found) {
                *error = "input layout references a vertex slot without data";
                return false;
            }
        }
    } else if (has_vertex_buffer) {
        CapturedVertexBinding binding;
        binding.slot = 0;
        binding.stride = draw->stride;
        binding.data = draw->vertex_data;
        draw->vertex_bindings.push_back(std::move(binding));
    }
    if (draw->vertex_bindings.empty() && !draw->input_elements.empty()) {
        *error = "input layout references a vertex slot without data";
        return false;
    }
    bool srgb = false;
    if (!IsColorRenderTargetFormat(draw->rtv_format) ||
        (!draw->texture_data.empty() &&
         ToVkFormat(draw->texture_format, &srgb) == VK_FORMAT_UNDEFINED)) {
        *error = "captured RTV or texture format is not supported";
        return false;
    }
    // texture.bin holds mip 0; the full chain comes from texture_slots.txt.
    if (!draw->texture_data.empty()) {
        const uint32_t texture_bytes =
            TextureDataSize(draw->texture_format, draw->texture_width,
                            draw->texture_height);
        // A cube or array legacy capture holds whole slices; the slot files
        // carry the per-view description.
        if (draw->texture_width == 0 || draw->texture_height == 0 ||
            texture_bytes == 0 || draw->texture_data.size() < texture_bytes ||
            draw->texture_data.size() % texture_bytes != 0) {
            *error = "captured texture is incomplete";
            return false;
        }
    }

    const std::array<const char*, 4> cb_files = {"vs_cb0.bin", "vs_cb1.bin",
                                                 "vs_cb2.bin", "vs_cb3.bin"};
    for (size_t i = 0; i < cb_files.size(); ++i) {
        std::vector<uint8_t> bytes;
        if (!ReadFile(root / cb_files[i], &bytes)) {
            // A slot the draw did not use may be absent; the shader's own
            // declaration decides whether it is required.
            continue;
        }
        if (bytes.size() < 16) {
            *error = std::string(cb_files[i]) + " is too small";
            return false;
        }
        draw->constant_buffers[i] = std::move(bytes);
    }
    for (size_t slot = 0; slot < 4; ++slot) {
        const std::string name = "ps_cb" + std::to_string(slot) + ".bin";
        std::vector<uint8_t> ps_cb;
        if (!ReadFile(root / name, &ps_cb)) continue;
        if (ps_cb.size() < 16) {
            *error = name + " is too small";
            return false;
        }
        draw->ps_constant_buffers[slot] = ps_cb;
    }
    draw->ps_constant_buffer = draw->ps_constant_buffers[0];
    if (draw->has_depth) {
        if (!ReadFile(root / "depth_before.bin", &draw->depth_before) ||
            draw->depth_before.size() !=
                static_cast<size_t>(draw->depth_width) * draw->depth_height * 8) {
            *error = "depth_before.bin is missing or has the wrong size";
            return false;
        }
        std::vector<uint8_t> depth_after;
        if (ReadFile(root / "depth_after.bin", &depth_after)) {
            if (depth_after.size() != draw->depth_before.size()) {
                *error = "depth_after.bin has the wrong size";
                return false;
            }
            draw->depth_after = std::move(depth_after);
            draw->has_depth_after = true;
        }
    }
    draw->textures.clear();
    // Slots are kept at their real register index; a hole below the highest
    // bound slot becomes a 1x1 black placeholder so tN maps to slot N.
    std::array<CapturedDrawTexture, 8> slot_textures{};
    std::array<bool, 8> slot_present{};
    std::string texture_slots;
    if (ReadText(root / "texture_slots.txt", &texture_slots)) {
        std::istringstream texture_stream(texture_slots);
        std::string texture_line;
        while (std::getline(texture_stream, texture_line)) {
            const auto tokens = ParseTokens(texture_line);
            const auto slot = tokens.find("slot");
            if (slot == tokens.end()) continue;
            uint32_t slot_index = 0;
            uint32_t ok = 0;
            uint32_t format = 0;
            uint32_t width = 0;
            uint32_t height = 0;
            uint32_t mips = 1;
            uint32_t srv_most = 0;
            uint32_t srv_mips = 1;
            uint32_t dim = 0;
            uint32_t array = 0;
            uint32_t samples = 0;
            if (!ParseU32(tokens, "slot", &slot_index) || slot_index > 7 ||
                !ParseU32(tokens, "ok", &ok)) {
                *error = "texture_slots.txt has a malformed slot line";
                return false;
            }
            if (ok == 0) continue;
            if (!ParseU32(tokens, "format", &format) ||
                !ParseU32(tokens, "width", &width) ||
                !ParseU32(tokens, "height", &height) ||
                !ParseU32(tokens, "mips", &mips) ||
                !ParseU32(tokens, "srv_most", &srv_most) ||
                !ParseU32(tokens, "srv_mips", &srv_mips) ||
                !ParseU32(tokens, "dim", &dim) ||
                !ParseU32(tokens, "array", &array) ||
                !ParseU32(tokens, "samples", &samples)) {
                *error = "texture_slots.txt is missing texture fields";
                return false;
            }
            const auto file = tokens.find("file");
            const auto chain = tokens.find("chain");
            if (file == tokens.end() || file->second.empty()) {
                *error = "texture_slots.txt has a slot without a file";
                return false;
            }
            std::string texture_file = file->second;
            if (mips > 1) {
                if (chain == tokens.end() || chain->second.empty()) {
                    *error = "a multi-mip texture slot has no chain file";
                    return false;
                }
                texture_file = chain->second;
            }
            // dim is the raw D3D11_SRV_DIMENSION recorded by the proxy:
            // 4 TEXTURE2D, 5 TEXTURE2DARRAY, 8 TEXTURE3D, 9 TEXTURECUBE.
            const bool is_2d = dim == 4;
            const bool is_array = dim == 5;
            const bool cube = dim == 9;
            const bool is_3d = dim == 8;
            if ((!is_2d && !is_array && !cube && !is_3d) || array == 0 ||
                (is_3d && array != 1) ||
                samples != 1 || mips == 0 || srv_mips == 0 ||
                srv_most + srv_mips > mips ||
                (!cube && !is_3d && array > 1 && mips != 1)) {
                *error = "only 2D, array, cube or 3D textures with a valid SRV range are supported";
                return false;
            }
            uint32_t volume_depth = 1;
            if (is_3d) {
                // Older captures do not record a Texture3D's depth, so a 3D
                // slot without the token still fails closed.
                volume_depth = 0;
                if (!ParseU32(tokens, "depth", &volume_depth) ||
                    volume_depth == 0) {
                    *error = "a 3D texture slot has no recorded depth";
                    return false;
                }
            }
            const uint32_t layers = cube ? 6u : array;
            const uint32_t texture_data_size =
                MipChainSize(format, width, height, mips) * layers * volume_depth;
            if (texture_data_size == 0) {
                *error = "captured texture format is not supported";
                return false;
            }
            if (IsUnsafeCaptureFilename(texture_file)) {
                *error = "texture slot file is not a safe filename";
                return false;
            }
            CapturedDrawTexture texture;
            texture.format = format;
            texture.width = width;
            texture.height = height;
            texture.mips = mips;
            texture.array = layers;
            texture.cube = cube;
            texture.depth = volume_depth;
            texture.arrayed = is_array || cube;
            if (!ReadFile(root / platform::WideFromUtf8(texture_file),
                          &texture.data) ||
                texture.data.size() != texture_data_size) {
                *error = "texture slot file is missing or has the wrong size";
                return false;
            }
            slot_textures[slot_index] = std::move(texture);
            slot_present[slot_index] = true;
        }
        uint32_t highest = 0;
        for (uint32_t slot = 0; slot < 8; ++slot) {
            if (slot_present[slot]) highest = slot;
        }
        for (uint32_t slot = 0; slot <= highest; ++slot) {
            if (slot_present[slot]) {
                draw->textures.push_back(std::move(slot_textures[slot]));
            } else {
                CapturedDrawTexture placeholder;
                placeholder.format = 28;
                placeholder.width = 1;
                placeholder.height = 1;
                placeholder.data.assign(4, 0);
                draw->textures.push_back(std::move(placeholder));
            }
        }
    }
    if (draw->textures.empty() && !draw->texture_data.empty()) {
        CapturedDrawTexture texture;
        texture.format = draw->texture_format;
        texture.width = draw->texture_width;
        texture.height = draw->texture_height;
        texture.data = draw->texture_data;
        draw->textures.push_back(std::move(texture));
    }
    // texture_ok=0 means the legacy single-texture metadata was not captured;
    // texture_slots.txt is then the only description of the bound SRVs.
    if (!draw->textures.empty() && draw->texture_width != 0 &&
        (draw->textures[0].format != draw->texture_format ||
         draw->textures[0].width != draw->texture_width ||
         draw->textures[0].height != draw->texture_height)) {
        *error = "texture_slots.txt disagrees with the manifest texture metadata";
        return false;
    }
    draw->directory = directory;
    return true;
}

bool LoadCapturedColorDraw(const std::string& directory, CapturedColorDraw* draw,
                           std::string* error) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "manifest.txt is missing";
        return false;
    }
    const auto values = ParseTokens(manifest);
    const auto type = values.find("type");
    if (type == values.end() || type->second != "DrawIndexed") {
        *error = "only DrawIndexed color captures are supported";
        return false;
    }
    if (!ParseU32(values, "draw_index", &draw->draw_index) ||
        !ParseU32(values, "index_count", &draw->index_count) ||
        !ParseU32(values, "start_index", &draw->start_index) ||
        !ParseU32(values, "stride", &draw->stride) ||
        !ParseU32(values, "rtv_format", &draw->rtv_format) ||
        !ParseU32(values, "rtv_width", &draw->width) ||
        !ParseU32(values, "rtv_height", &draw->height)) {
        *error = "manifest.txt is missing required color-draw fields";
        return false;
    }
    uint32_t ib_format = 0;
    uint32_t vb_offset = 0;
    uint32_t ib_offset = 0;
    uint32_t topology = 0;
    uint32_t fill = 0;
    uint32_t rtv_ok = 0;
    if (!ParseU32(values, "ib_format", &ib_format) ||
        !ParseU32(values, "vb_offset", &vb_offset) ||
        !ParseU32(values, "ib_offset", &ib_offset) ||
        !ParseU32(values, "topology", &topology) || !ParseU32(values, "fill", &fill) ||
        !ParseU32(values, "rtv_ok", &rtv_ok)) {
        *error = "manifest.txt is missing color-draw buffer/raster metadata";
        return false;
    }
    if (ib_format != 57 || vb_offset != 0 || ib_offset != 0 || topology != 4 ||
        fill != 3 || rtv_ok != 1) {
        *error = "color-draw buffer/raster state is not supported";
        return false;
    }
    ParseU32(values, "rtv_samples", &draw->rtv_samples);
    ParseU32(values, "cull", &draw->cull);
    ParseU32(values, "blend", &draw->blend);
    ParseU32(values, "depth", &draw->depth);
    ParseU32(values, "write_mask", &draw->write_mask);
    if (!ParseU32(values, "rtv_samples", &draw->rtv_samples)) {
        std::string probe;
        if (ReadText(root / "rtv_probe.txt", &probe)) {
            ParseU32(ParseTokens(probe), "samples", &draw->rtv_samples);
        }
    }
    ParseHash(values, "vs", &draw->vs_hash);
    ParseHash(values, "ps", &draw->ps_hash);
    ParseI32(values, "base_vertex", &draw->base_vertex);
    const auto viewport = values.find("viewport");
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &draw->viewport_x,
                 &draw->viewport_y, &draw->viewport_width,
                 &draw->viewport_height) != 4 ||
        draw->viewport_width <= 0.0f || draw->viewport_height <= 0.0f) {
        *error = "manifest.txt has an invalid viewport";
        return false;
    }
    if (draw->cull != 1) {
        *error = "color-draw replay supports only cull-none captures";
        return false;
    }
    if (draw->blend != 0) {
        *error = "color-draw replay supports only blend-disabled captures";
        return false;
    }
    if (draw->depth != 0) {
        *error = "color-draw replay does not support depth-tested captures";
        return false;
    }
    if (draw->write_mask != 15) {
        *error = "color-draw replay requires all color channels written";
        return false;
    }
    std::string layout_text;
    if (!ReadText(root / "input_layout.txt", &layout_text)) {
        *error = "input_layout.txt is missing";
        return false;
    }
    std::istringstream layout_stream(layout_text);
    std::string line;
    while (std::getline(layout_stream, line)) {
        const auto element = ParseTokens(line);
        const auto semantic = element.find("semantic");
        if (semantic == element.end()) continue;
        uint32_t index = 0;
        uint32_t format = 0;
        uint32_t offset = 0;
        uint32_t slot = 0;
        uint32_t classification = 0;
        ParseU32(element, "semantic_index", &index);
        ParseU32(element, "format", &format);
        ParseU32(element, "offset", &offset);
        ParseU32(element, "slot", &slot);
        ParseU32(element, "classification", &classification);
        uint32_t location = 0xffffffffu;
        if (SemanticIs(semantic->second, "POSITION") && index == 0) location = 0;
        if (SemanticIs(semantic->second, "COLOR") && index == 0) location = 1;
        if (location == 0xffffffffu) continue;
        if (slot != 0 || classification != 0) {
            *error = "only input slot 0 with per-vertex data is supported";
            return false;
        }
        draw->attributes.push_back({location, 0, offset, format});
    }
    if (draw->attributes.size() != 2) {
        *error = "color capture requires exactly POSITION0 and COLOR0";
        return false;
    }
    for (const auto& attribute : draw->attributes) {
        uint64_t size = 0;
        switch (attribute.format) {
        case 2: size = 16; break;
        case 6: size = 12; break;
        case 16: size = 8; break;
        case 28: size = 4; break;
        default: break;
        }
        if (size == 0 ||
            static_cast<uint64_t>(attribute.offset) + size > draw->stride) {
            *error = "color capture attribute has an unsupported format or stride";
            return false;
        }
    }
    if (draw->index_count == 0 || draw->stride == 0 ||
        !ReadFile(root / "vb.bin", &draw->vertex_data) ||
        !ReadFile(root / "ib.bin", &draw->index_data) ||
        !ReadFile(root / "rtv_before.bin", &draw->before) ||
        !ReadFile(root / "rtv_after.bin", &draw->after)) {
        *error = "captured color-draw binaries are missing";
        return false;
    }
    if (draw->width == 0 || draw->height == 0 ||
        draw->before.size() != static_cast<size_t>(draw->width) * draw->height * 4 ||
        draw->after.size() != draw->before.size()) {
        *error = "RTV dimensions do not match the captured buffers";
        return false;
    }
    if (draw->vertex_data.size() < draw->stride ||
        draw->index_data.size() <
            (static_cast<size_t>(draw->start_index) + draw->index_count) * 2) {
        *error = "captured color geometry is incomplete";
        return false;
    }
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < draw->index_count; ++i) {
        uint16_t index = 0;
        std::memcpy(&index,
                    draw->index_data.data() +
                        (static_cast<size_t>(draw->start_index) + i) * 2,
                    sizeof(index));
        if (index > max_index) max_index = index;
    }
    const int64_t highest_vertex =
        static_cast<int64_t>(draw->base_vertex) + static_cast<int64_t>(max_index);
    if (highest_vertex < 0 ||
        (static_cast<uint64_t>(highest_vertex) + 1) * draw->stride >
            draw->vertex_data.size()) {
        *error = "captured vertex data does not cover the indexed draw";
        return false;
    }
    bool srgb = false;
    if (ToVkFormat(draw->rtv_format, &srgb) == VK_FORMAT_UNDEFINED) {
        *error = "captured RTV format is not supported";
        return false;
    }
    return true;
}

uint64_t Bc1MipSize(uint32_t width, uint32_t height) {
    return (static_cast<uint64_t>((width + 3) / 4) * ((height + 3) / 4)) * 8;
}

uint64_t Bc1ChainSize(uint32_t width, uint32_t height, uint32_t mips) {
    uint64_t total = 0;
    for (uint32_t mip = 0; mip < mips; ++mip) {
        total += Bc1MipSize((std::max)(1u, width >> mip), (std::max)(1u, height >> mip));
    }
    return total;
}

bool LoadCapturedApertureSpriteDraw(const std::string& directory,
                                    CapturedApertureSpriteDraw* draw,
                                    std::string* error) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "manifest.txt is missing";
        return false;
    }
    const auto values = ParseTokens(manifest);
    const auto type = values.find("type");
    if (type == values.end() || type->second != "DrawIndexed") {
        *error = "Aperture sprite replay requires a DrawIndexed capture";
        return false;
    }
    uint32_t topology = 0;
    uint32_t fill = 0;
    uint32_t cull = 1;
    uint32_t depth = 0;
    uint32_t blend = 0;
    uint32_t texture_ok = 0;
    uint32_t sampler_ok = 0;
    uint32_t sampler_filter = 0;
    uint32_t ib_format = 0;
    uint32_t vb_offset = 0;
    uint32_t ib_offset = 0;
    uint32_t rtv_ok = 0;
    uint32_t srv_most = 0;
    uint32_t srv_mips = 0;
    if (!ParseU32(values, "draw_index", &draw->draw_index) ||
        !ParseU32(values, "index_count", &draw->index_count) ||
        !ParseU32(values, "start_index", &draw->start_index) ||
        !ParseI32(values, "base_vertex", &draw->base_vertex) ||
        !ParseU32(values, "stride", &draw->stride) ||
        !ParseU32(values, "rtv_format", &draw->rtv_format) ||
        !ParseU32(values, "rtv_width", &draw->width) ||
        !ParseU32(values, "rtv_height", &draw->height) ||
        !ParseU32(values, "rtv_ok", &rtv_ok) ||
        !ParseU32(values, "ib_format", &ib_format) ||
        !ParseU32(values, "vb_offset", &vb_offset) ||
        !ParseU32(values, "ib_offset", &ib_offset) ||
        !ParseU32(values, "texture_ok", &texture_ok) ||
        !ParseU32(values, "texture_format", &draw->texture_format) ||
        !ParseU32(values, "texture_width", &draw->texture_width) ||
        !ParseU32(values, "texture_height", &draw->texture_height) ||
        !ParseU32(values, "texture_mips", &draw->texture_mips) ||
        !ParseU32(values, "texture_srv_most", &srv_most) ||
        !ParseU32(values, "texture_srv_mips", &srv_mips) ||
        !ParseU32(values, "write_mask", &draw->write_mask) ||
        !ParseU32(values, "src_blend", &draw->src_blend) ||
        !ParseU32(values, "dest_blend", &draw->dest_blend) ||
        !ParseU32(values, "blend_op", &draw->blend_op) ||
        !ParseU32(values, "src_blend_alpha", &draw->src_blend_alpha) ||
        !ParseU32(values, "dest_blend_alpha", &draw->dest_blend_alpha) ||
        !ParseU32(values, "blend_op_alpha", &draw->blend_op_alpha) ||
        !ParseU32(values, "topology", &topology) ||
        !ParseU32(values, "fill", &fill) ||
        !ParseU32(values, "cull", &cull) ||
        !ParseU32(values, "depth", &depth) ||
        !ParseU32(values, "blend", &blend) ||
        !ParseU32(values, "sampler_ok", &sampler_ok) ||
        !ParseU32(values, "sampler_filter", &sampler_filter) ||
        !ParseU32(values, "address_u", &draw->address_u) ||
        !ParseU32(values, "address_v", &draw->address_v) ||
        !ParseU32(values, "address_w", &draw->address_w)) {
        *error = "manifest.txt is missing Aperture sprite state";
        return false;
    }
    if (draw->rtv_format != 29 || draw->texture_format != 72) {
        *error = "Aperture sprite replay requires an R8G8B8A8_SRGB RTV and BC1_SRGB texture";
        return false;
    }
    if (draw->width == 0 || draw->height == 0 || draw->stride < 24 ||
        draw->texture_width == 0 || draw->texture_height == 0 ||
        draw->texture_mips == 0 || draw->texture_mips > 16) {
        *error = "Aperture sprite dimensions are invalid";
        return false;
    }
    if (ib_format != 57 || vb_offset != 0 || ib_offset != 0 || rtv_ok != 1) {
        *error = "Aperture sprite buffer/RTV metadata is not supported";
        return false;
    }
    if (srv_most != 0 || srv_mips != draw->texture_mips) {
        *error = "Aperture sprite SRV does not cover the full captured mip chain";
        return false;
    }
    if (topology != 4 || fill != 3 || cull != 1 || depth != 0 || blend != 1 ||
        draw->write_mask != 7 || draw->src_blend != 5 || draw->dest_blend != 6 ||
        draw->blend_op != 1 || draw->src_blend_alpha != 5 ||
        draw->dest_blend_alpha != 6 || draw->blend_op_alpha != 1) {
        *error = "Aperture sprite blend/raster state is not supported";
        return false;
    }
    if (texture_ok == 0 || sampler_ok == 0 || sampler_filter != 21 ||
        (draw->address_u != 1 && draw->address_u != 3) ||
        (draw->address_v != 1 && draw->address_v != 3) ||
        (draw->address_w != 1 && draw->address_w != 3)) {
        *error = "Aperture sprite sampler state is not supported";
        return false;
    }
    const auto viewport = values.find("viewport");
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &draw->viewport_x,
                 &draw->viewport_y, &draw->viewport_width,
                 &draw->viewport_height) != 4 ||
        draw->viewport_width <= 0.0f || draw->viewport_height <= 0.0f) {
        *error = "manifest.txt has an invalid viewport";
        return false;
    }
    if (!ParseHash(values, "vs", &draw->vs_hash) ||
        !ParseHash(values, "ps", &draw->ps_hash)) {
        *error = "manifest.txt is missing shader hashes";
        return false;
    }
    if (!ParseU32(values, "rtv_samples", &draw->rtv_samples)) {
        std::string probe;
        if (ReadText(root / "rtv_probe.txt", &probe)) {
            ParseU32(ParseTokens(probe), "samples", &draw->rtv_samples);
        }
    }

    std::string layout_text;
    if (!ReadText(root / "input_layout.txt", &layout_text)) {
        *error = "input_layout.txt is missing";
        return false;
    }
    std::istringstream layout_stream(layout_text);
    std::string line;
    bool have_position = false;
    bool have_color = false;
    bool have_texcoord = false;
    while (std::getline(layout_stream, line)) {
        const auto element = ParseTokens(line);
        const auto semantic = element.find("semantic");
        if (semantic == element.end()) continue;
        uint32_t index = 0;
        uint32_t format = 0;
        uint32_t offset = 0;
        uint32_t slot = 0;
        uint32_t classification = 0;
        ParseU32(element, "semantic_index", &index);
        ParseU32(element, "format", &format);
        ParseU32(element, "offset", &offset);
        ParseU32(element, "slot", &slot);
        ParseU32(element, "classification", &classification);
        uint32_t location = 0xffffffffu;
        if (SemanticIs(semantic->second, "POSITION") && index == 0) {
            location = 0;
            have_position = true;
        } else if (SemanticIs(semantic->second, "COLOR") && index == 0) {
            location = 1;
            have_color = true;
        } else if (SemanticIs(semantic->second, "TEXCOORD") && index == 0) {
            location = 2;
            have_texcoord = true;
        } else {
            continue;
        }
        if (slot != 0 || classification != 0) {
            *error = "Aperture sprite input layout is not tightly packed per-vertex data";
            return false;
        }
        const uint64_t attribute_size = location == 0 ? 12u : (location == 1 ? 4u : 8u);
        if (static_cast<uint64_t>(offset) + attribute_size > draw->stride) {
            *error = "Aperture sprite attribute exceeds the vertex stride";
            return false;
        }
        draw->attributes.push_back({location, 0, offset, format});
    }
    if (!have_position || !have_color || !have_texcoord || draw->attributes.size() != 3) {
        *error = "Aperture sprite input layout requires POSITION0/COLOR0/TEXCOORD0";
        return false;
    }
    std::sort(draw->attributes.begin(), draw->attributes.end(),
              [](const CapturedVertexAttribute& a, const CapturedVertexAttribute& b) {
                  return a.location < b.location;
              });
    if (draw->attributes[0].format != 6 || draw->attributes[1].format != 28 ||
        draw->attributes[2].format != 16) {
        *error = "Aperture sprite vertex formats are not supported";
        return false;
    }

    if (!ReadFile(root / "vb.bin", &draw->vertex_data) ||
        !ReadFile(root / "ib.bin", &draw->index_data) ||
        !ReadFile(root / "texture_chain.bin", &draw->texture_chain) ||
        !ReadFile(root / "ps_cb0.bin", &draw->ps_cb) ||
        !ReadFile(root / "rtv_before.bin", &draw->before) ||
        !ReadFile(root / "rtv_after.bin", &draw->after)) {
        *error = "Aperture sprite capture binaries are missing";
        return false;
    }
    const uint64_t chain_size =
        Bc1ChainSize(draw->texture_width, draw->texture_height, draw->texture_mips);
    if (draw->texture_chain.size() != chain_size) {
        *error = "texture_chain.bin does not match the captured BC1 mip chain";
        return false;
    }
    if (draw->ps_cb.size() != 32) {
        *error = "ps_cb0.bin must contain the 32-byte captured PS constant buffer";
        return false;
    }
    if (draw->index_count == 0 ||
        draw->index_data.size() <
            (static_cast<size_t>(draw->start_index) + draw->index_count) * 2) {
        *error = "captured index data is shorter than the draw range";
        return false;
    }
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < draw->index_count; ++i) {
        uint16_t index = 0;
        std::memcpy(&index,
                    draw->index_data.data() +
                        (static_cast<size_t>(draw->start_index) + i) * 2,
                    sizeof(index));
        if (index > max_index) max_index = index;
    }
    const int64_t highest_vertex =
        static_cast<int64_t>(draw->base_vertex) + static_cast<int64_t>(max_index);
    if (highest_vertex < 0 ||
        (static_cast<uint64_t>(highest_vertex) + 1) * draw->stride >
            draw->vertex_data.size()) {
        *error = "captured vertex data does not cover the indexed draw";
        return false;
    }
    const size_t rtv_bytes = static_cast<size_t>(draw->width) * draw->height * 4;
    if (draw->before.size() != rtv_bytes || draw->after.size() != rtv_bytes) {
        *error = "RTV dimensions do not match the captured buffers";
        return false;
    }
    return true;
}

uint64_t Bc3MipSize(uint32_t width, uint32_t height) {
    return (static_cast<uint64_t>((width + 3) / 4) * ((height + 3) / 4)) * 16;
}

uint64_t Bc3ChainSize(uint32_t width, uint32_t height, uint32_t mips) {
    uint64_t total = 0;
    for (uint32_t mip = 0; mip < mips; ++mip) {
        total += Bc3MipSize((std::max)(1u, width >> mip), (std::max)(1u, height >> mip));
    }
    return total;
}

uint64_t LinearMipSize(uint32_t format, uint32_t width, uint32_t height) {
    switch (format) {
    case 28:
    case 29:
    case 87:
    case 91:
        return static_cast<uint64_t>(width) * height * 4;
    case 61:
    case 65:
        return static_cast<uint64_t>(width) * height;
    default:
        return 0;
    }
}

uint64_t LinearChainSize(uint32_t format, uint32_t width, uint32_t height,
                         uint32_t mips) {
    uint64_t total = 0;
    for (uint32_t mip = 0; mip < mips; ++mip) {
        total += LinearMipSize(format, (std::max)(1u, width >> mip),
                               (std::max)(1u, height >> mip));
    }
    return total;
}

// The proxy captures the whole depth-stencil texel. Vulkan copies a single
// aspect, so D32_FLOAT_S8X24 must be repacked to a tight 4-byte depth plane;
// otherwise the stencil/padding word is consumed as the next depth sample.
std::vector<uint8_t> PackDepthAspect(uint32_t format, uint32_t width, uint32_t height,
                                     const std::vector<uint8_t>& source) {
    const size_t pixels = static_cast<size_t>(width) * height;
    size_t source_bpp = 0;
    switch (format) {
    // Only format 20 is currently accepted by the replay loaders; the other
    // depth formats are kept in sync here for future enablement.
    case 20: source_bpp = 8; break;  // D32_FLOAT_S8X24_UINT
    case 40: source_bpp = 4; break;  // D32_FLOAT
    case 45: source_bpp = 4; break;  // D24_UNORM_S8_UINT
    case 55: source_bpp = 2; break;  // D16_UNORM
    default: return {};
    }
    if (source.size() != pixels * source_bpp) return {};
    if (source_bpp == 4 || source_bpp == 2) return source;
    std::vector<uint8_t> packed(pixels * 4);
    for (size_t i = 0; i < pixels; ++i) {
        std::memcpy(packed.data() + i * 4, source.data() + i * 8, 4);
    }
    return packed;
}

std::vector<uint8_t> PackStencilAspect(uint32_t format, uint32_t width, uint32_t height,
                                       const std::vector<uint8_t>& source) {
    const size_t pixels = static_cast<size_t>(width) * height;
    size_t source_bpp = 0;
    size_t stencil_offset = 0;
    switch (format) {
    case 20: source_bpp = 8; stencil_offset = 4; break;  // D32_FLOAT_S8X24_UINT
    case 45: source_bpp = 4; stencil_offset = 3; break;  // D24_UNORM_S8_UINT
    default: return {};
    }
    if (source.size() != pixels * source_bpp) return {};
    std::vector<uint8_t> packed(pixels);
    for (size_t i = 0; i < pixels; ++i) {
        packed[i] = source[i * source_bpp + stencil_offset];
    }
    return packed;
}

VkCompareOp ToVkCompareOp(uint32_t op) {
    switch (op) {
    case 1: return VK_COMPARE_OP_NEVER;
    case 2: return VK_COMPARE_OP_LESS;
    case 3: return VK_COMPARE_OP_EQUAL;
    case 4: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case 5: return VK_COMPARE_OP_GREATER;
    case 6: return VK_COMPARE_OP_NOT_EQUAL;
    case 7: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case 8: return VK_COMPARE_OP_ALWAYS;
    default: return VK_COMPARE_OP_NEVER;
    }
}

VkStencilOp ToVkStencilOp(uint32_t op) {
    switch (op) {
    case 1: return VK_STENCIL_OP_KEEP;
    case 2: return VK_STENCIL_OP_ZERO;
    case 3: return VK_STENCIL_OP_REPLACE;
    case 4: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case 5: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case 6: return VK_STENCIL_OP_INVERT;
    case 7: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
    case 8: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
    default: return VK_STENCIL_OP_KEEP;
    }
}

bool LoadCapturedDepthBackgroundDraw(const std::string& directory,
                                     CapturedDepthBackgroundDraw* draw,
                                     std::string* error) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "manifest.txt is missing";
        return false;
    }
    const auto values = ParseTokens(manifest);
    const auto type = values.find("type");
    if (type == values.end() || type->second != "DrawIndexed") {
        *error = "depth background replay requires a DrawIndexed capture";
        return false;
    }
    uint32_t topology = 0;
    uint32_t fill = 0;
    uint32_t cull = 1;
    uint32_t depth = 0;
    uint32_t depth_write = 0;
    uint32_t depth_func = 0;
    uint32_t dsv_ok = 0;
    uint32_t stencil = 0;
    uint32_t blend = 0;
    uint32_t texture_ok = 0;
    uint32_t sampler_ok = 0;
    uint32_t sampler_filter = 0;
    uint32_t srv_most = 0;
    uint32_t srv_mips = 0;
    uint32_t address_u = 0;
    uint32_t address_v = 0;
    uint32_t address_w = 0;
    uint32_t ib_format = 0;
    uint32_t vb_offset = 0;
    uint32_t ib_offset = 0;
    uint32_t rtv_ok = 0;
    uint32_t rtv_samples = 1;
    uint32_t depth_read_only = 0;
    uint32_t depth_mip_slice = 0;
    if (!ParseU32(values, "draw_index", &draw->draw_index) ||
        !ParseU32(values, "index_count", &draw->index_count) ||
        !ParseU32(values, "start_index", &draw->start_index) ||
        !ParseI32(values, "base_vertex", &draw->base_vertex) ||
        !ParseU32(values, "rtv_format", &draw->rtv_format) ||
        !ParseU32(values, "rtv_width", &draw->width) ||
        !ParseU32(values, "rtv_height", &draw->height) ||
        !ParseU32(values, "rtv_ok", &rtv_ok) ||
        !ParseU32(values, "rtv_samples", &rtv_samples) ||
        !ParseU32(values, "ib_format", &ib_format) ||
        !ParseU32(values, "vb_offset", &vb_offset) ||
        !ParseU32(values, "ib_offset", &ib_offset) ||
        !ParseU32(values, "texture_ok", &texture_ok) ||
        !ParseU32(values, "texture_format", &draw->texture_format) ||
        !ParseU32(values, "texture_width", &draw->texture_width) ||
        !ParseU32(values, "texture_height", &draw->texture_height) ||
        !ParseU32(values, "texture_mips", &draw->texture_mips) ||
        !ParseU32(values, "texture_srv_most", &srv_most) ||
        !ParseU32(values, "texture_srv_mips", &srv_mips) ||
        !ParseU32(values, "depth_format", &draw->depth_format) ||
        !ParseU32(values, "depth_width", &draw->depth_width) ||
        !ParseU32(values, "depth_height", &draw->depth_height) ||
        !ParseU32(values, "depth_samples", &draw->depth_samples) ||
        !ParseU32(values, "depth_read_only", &depth_read_only) ||
        !ParseU32(values, "depth_mip_slice", &depth_mip_slice) ||
        !ParseU32(values, "write_mask", &draw->write_mask) ||
        !ParseU32(values, "src_blend", &draw->src_blend) ||
        !ParseU32(values, "dest_blend", &draw->dest_blend) ||
        !ParseU32(values, "blend_op", &draw->blend_op) ||
        !ParseU32(values, "src_blend_alpha", &draw->src_blend_alpha) ||
        !ParseU32(values, "dest_blend_alpha", &draw->dest_blend_alpha) ||
        !ParseU32(values, "blend_op_alpha", &draw->blend_op_alpha) ||
        !ParseU32(values, "topology", &topology) ||
        !ParseU32(values, "fill", &fill) ||
        !ParseU32(values, "cull", &cull) ||
        !ParseU32(values, "depth", &depth) ||
        !ParseU32(values, "depth_write", &depth_write) ||
        !ParseU32(values, "depth_func", &depth_func) ||
        !ParseU32(values, "dsv_ok", &dsv_ok) ||
        !ParseU32(values, "stencil", &stencil) ||
        !ParseU32(values, "blend", &blend) ||
        !ParseU32(values, "sampler_ok", &sampler_ok) ||
        !ParseU32(values, "sampler_filter", &sampler_filter) ||
        !ParseU32(values, "address_u", &address_u) ||
        !ParseU32(values, "address_v", &address_v) ||
        !ParseU32(values, "address_w", &address_w)) {
        *error = "manifest.txt is missing depth-background state";
        return false;
    }
    if (draw->rtv_format != 28 || draw->texture_format != 77) {
        *error = "depth background replay requires an RGBA8 RTV and BC3 texture";
        return false;
    }
    if (draw->width == 0 || draw->height == 0 || draw->depth_width != draw->width ||
        draw->depth_height != draw->height || draw->depth_samples != 1 ||
        draw->depth_format != 20) {
        *error = "depth background replay requires a matching D32_FLOAT_S8X24 depth target";
        return false;
    }
    if (ib_format != 57 || vb_offset != 0 || ib_offset != 0 || rtv_ok != 1 ||
        rtv_samples != 1 || depth_mip_slice != 0) {
        *error = "depth background buffer/RTV metadata is not supported";
        return false;
    }
    if (depth_read_only != 0 && depth_write != 0) {
        depth_write = 0;
    }
    draw->rtv_samples = rtv_samples;
    if (srv_most != 0 || srv_mips != draw->texture_mips) {
        *error = "depth background SRV does not cover the full captured mip chain";
        return false;
    }
    if (topology != 4 || fill != 3 || cull != 1 || depth != 1 || depth_write != 0 ||
        depth_func != 7 || dsv_ok != 1 || stencil != 0 || blend != 1 ||
        draw->write_mask != 15 || draw->src_blend != 2 || draw->dest_blend != 6 ||
        draw->blend_op != 1 || draw->src_blend_alpha != 2 ||
        draw->dest_blend_alpha != 6 || draw->blend_op_alpha != 1) {
        *error = "depth background blend/raster state is not supported";
        return false;
    }
    if (texture_ok == 0 || sampler_ok == 0 || sampler_filter != 21 ||
        address_u != 3 || address_v != 3 || address_w != 3) {
        *error = "depth background sampler state is not supported";
        return false;
    }
    const auto viewport = values.find("viewport");
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &draw->viewport_x,
                 &draw->viewport_y, &draw->viewport_width,
                 &draw->viewport_height) != 4 ||
        draw->viewport_width <= 0.0f || draw->viewport_height <= 0.0f) {
        *error = "manifest.txt has an invalid viewport";
        return false;
    }
    if (!ParseHash(values, "vs", &draw->vs_hash) ||
        !ParseHash(values, "ps", &draw->ps_hash)) {
        *error = "manifest.txt is missing shader hashes";
        return false;
    }

    std::string layout_text;
    if (!ReadText(root / "input_layout.txt", &layout_text)) {
        *error = "input_layout.txt is missing";
        return false;
    }
    std::istringstream layout_stream(layout_text);
    std::string line;
    bool have_position = false;
    bool have_color = false;
    bool have_texcoord = false;
    while (std::getline(layout_stream, line)) {
        const auto element = ParseTokens(line);
        const auto semantic = element.find("semantic");
        if (semantic == element.end()) continue;
        uint32_t index = 0;
        uint32_t format = 0;
        uint32_t offset = 0;
        uint32_t slot = 0;
        uint32_t classification = 0;
        ParseU32(element, "semantic_index", &index);
        ParseU32(element, "format", &format);
        ParseU32(element, "offset", &offset);
        ParseU32(element, "slot", &slot);
        ParseU32(element, "classification", &classification);
        uint32_t location = 0xffffffffu;
        if (SemanticIs(semantic->second, "POSITION") && index == 0) {
            location = 0;
            have_position = true;
        } else if (SemanticIs(semantic->second, "COLOR") && index == 0) {
            location = 1;
            have_color = true;
        } else if (SemanticIs(semantic->second, "TEXCOORD") && index == 0) {
            location = 2;
            have_texcoord = true;
        } else {
            continue;
        }
        if (classification != 0) {
            *error = "depth background replay requires per-vertex input data";
            return false;
        }
        draw->attributes.push_back({location, slot, offset, format});
    }
    if (!have_position || !have_color || !have_texcoord || draw->attributes.size() != 3) {
        *error = "depth background replay requires POSITION0/COLOR0/TEXCOORD0";
        return false;
    }
    std::sort(draw->attributes.begin(), draw->attributes.end(),
              [](const CapturedDepthAttribute& a, const CapturedDepthAttribute& b) {
                  return a.location < b.location;
              });
    if (draw->attributes[0].format != 6 || draw->attributes[1].format != 28 ||
        draw->attributes[2].format != 16) {
        *error = "depth background vertex formats are not supported";
        return false;
    }

    std::string vb_text;
    if (!ReadText(root / "vb_slots.txt", &vb_text)) {
        *error = "vb_slots.txt is missing";
        return false;
    }
    std::istringstream vb_stream(vb_text);
    while (std::getline(vb_stream, line)) {
        const auto element = ParseTokens(line);
        uint32_t slot = 0;
        uint32_t stride = 0;
        uint32_t offset = 0;
        const auto file = element.find("file");
        if (!ParseU32(element, "slot", &slot) || !ParseU32(element, "stride", &stride) ||
            !ParseU32(element, "offset", &offset) || file == element.end()) {
            continue;
        }
        if (!SafeCaptureFile(file->second, "vb")) {
            *error = "vb_slots.txt contains an unsafe file name";
            return false;
        }
        if (slot > 2) {
            continue;
        }
        CapturedVertexBinding binding;
        binding.slot = slot;
        binding.stride = stride;
        binding.offset = offset;
        if (!ReadFile(root / file->second, &binding.data)) {
            *error = "a captured vertex buffer is missing";
            return false;
        }
        draw->vertex_bindings.push_back(std::move(binding));
    }
    std::sort(draw->vertex_bindings.begin(), draw->vertex_bindings.end(),
              [](const CapturedVertexBinding& a, const CapturedVertexBinding& b) {
                  return a.slot < b.slot;
              });
    if (draw->vertex_bindings.size() != 3) {
        *error = "depth background replay requires vertex slots 0, 1 and 2";
        return false;
    }
    const auto vertex_format_size = [](uint32_t format) -> uint32_t {
        switch (format) {
        case 6: return 12;
        case 28: return 4;
        case 16: return 8;
        default: return 0;
        }
    };
    for (const auto& attribute : draw->attributes) {
        const auto found = std::find_if(
            draw->vertex_bindings.begin(), draw->vertex_bindings.end(),
            [&attribute](const CapturedVertexBinding& binding) {
                return binding.slot == attribute.slot;
            });
        const uint32_t attribute_size = vertex_format_size(attribute.format);
        if (found == draw->vertex_bindings.end() || attribute_size == 0) {
            *error = "captured vertex buffers do not cover the input layout";
            return false;
        }
        if ((found->stride != 0 &&
             static_cast<uint64_t>(attribute.offset) + attribute_size >
                 found->stride) ||
            static_cast<uint64_t>(attribute.offset) + attribute_size >
                found->data.size()) {
            *error = "captured vertex attribute exceeds its binding";
            return false;
        }
    }

    std::string cb_text;
    if (!ReadText(root / "constant_buffers.txt", &cb_text)) {
        *error = "constant_buffers.txt is missing";
        return false;
    }
    const uint64_t cb_sizes[4] = {48, 176, 368, 32};
    std::istringstream cb_stream(cb_text);
    uint32_t cb_found = 0;
    while (std::getline(cb_stream, line)) {
        const auto element = ParseTokens(line);
        const auto stage = element.find("stage");
        const auto file = element.find("file");
        uint32_t slot = 0;
        if (stage == element.end() || stage->second != "vs" || file == element.end() ||
            !ParseU32(element, "slot", &slot) || slot >= 4) {
            continue;
        }
        if (!SafeCaptureFile(file->second, "vs_cb")) {
            *error = "constant_buffers.txt contains an unsafe file name";
            return false;
        }
        if (!ReadFile(root / file->second, &draw->constant_buffers[slot]) ||
            draw->constant_buffers[slot].size() != cb_sizes[slot]) {
            *error = "captured VS constant buffers do not match the expected sizes";
            return false;
        }
        ++cb_found;
    }
    if (cb_found != 4) {
        *error = "depth background replay requires VS CB0-CB3";
        return false;
    }

    if (!ReadFile(root / "ib.bin", &draw->index_data) ||
        !ReadFile(root / "texture_chain.bin", &draw->texture_chain) ||
        !ReadFile(root / "depth_before.bin", &draw->depth_before) ||
        !ReadFile(root / "rtv_before.bin", &draw->before) ||
        !ReadFile(root / "rtv_after.bin", &draw->after)) {
        *error = "depth background capture binaries are missing";
        return false;
    }
    const uint64_t chain_size =
        Bc3ChainSize(draw->texture_width, draw->texture_height, draw->texture_mips);
    if (draw->texture_chain.size() != chain_size) {
        *error = "texture_chain.bin does not match the captured BC3 mip chain";
        return false;
    }
    const size_t depth_bytes =
        static_cast<size_t>(draw->depth_width) * draw->depth_height * 8;
    if (draw->depth_before.size() != depth_bytes) {
        *error = "depth_before.bin does not match the captured depth target";
        return false;
    }
    if (draw->index_count == 0 ||
        draw->index_data.size() <
            (static_cast<size_t>(draw->start_index) + draw->index_count) * 2) {
        *error = "captured index data is shorter than the draw range";
        return false;
    }
    uint32_t min_index = UINT32_MAX;
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < draw->index_count; ++i) {
        uint16_t index = 0;
        std::memcpy(&index,
                    draw->index_data.data() +
                        (static_cast<size_t>(draw->start_index) + i) * 2,
                    sizeof(index));
        if (index < min_index) min_index = index;
        if (index > max_index) max_index = index;
    }
    const int64_t lowest_vertex =
        static_cast<int64_t>(draw->base_vertex) + static_cast<int64_t>(min_index);
    const int64_t highest_vertex =
        static_cast<int64_t>(draw->base_vertex) + static_cast<int64_t>(max_index);
    for (const auto& binding : draw->vertex_bindings) {
        const uint32_t stride = binding.stride == 0 ? 1 : binding.stride;
        if (lowest_vertex < 0 || highest_vertex < 0 ||
            (static_cast<uint64_t>(highest_vertex) + 1) * stride > binding.data.size()) {
            *error = "captured vertex data does not cover the indexed draw";
            return false;
        }
    }
    const size_t rtv_bytes = static_cast<size_t>(draw->width) * draw->height * 4;
    if (draw->before.size() != rtv_bytes || draw->after.size() != rtv_bytes) {
        *error = "RTV dimensions do not match the captured buffers";
        return false;
    }
    return true;
}

bool LoadCapturedAtlasTextDraw(const std::string& directory, CapturedAtlasTextDraw* draw,
                               std::string* error) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "manifest.txt is missing";
        return false;
    }
    const auto values = ParseTokens(manifest);
    const auto type = values.find("type");
    if (type == values.end() || type->second != "DrawIndexed") {
        *error = "atlas text replay requires a DrawIndexed capture";
        return false;
    }
    uint32_t topology = 0, fill = 0, cull = 0, depth = 0, depth_write = 0;
    uint32_t dsv_ok = 0, stencil = 0, blend = 0, texture_ok = 0;
    uint32_t sampler_ok = 0, sampler_filter = 0, address_u = 0, address_v = 0;
    uint32_t address_w = 0, ib_format = 0, vb_offset = 0, ib_offset = 0, rtv_ok = 0;
    uint32_t rtv_samples = 1, depth_read_only = 0, depth_mip_slice = 0;
    uint32_t stencil_read = 0, stencil_write = 0, stencil_ref = 0;
    uint32_t front_func = 0, front_pass = 0, front_fail = 0, front_zfail = 0;
    uint32_t back_func = 0, back_pass = 0, back_fail = 0, back_zfail = 0;
    uint32_t texture_format = 0, texture_width = 0, texture_height = 0;
    uint32_t texture_mips = 0, srv_most = 0, srv_mips = 0;
    if (!ParseU32(values, "draw_index", &draw->draw_index) ||
        !ParseU32(values, "index_count", &draw->index_count) ||
        !ParseU32(values, "start_index", &draw->start_index) ||
        !ParseI32(values, "base_vertex", &draw->base_vertex) ||
        !ParseU32(values, "stride", &draw->stride) ||
        !ParseU32(values, "rtv_format", &draw->rtv_format) ||
        !ParseU32(values, "rtv_width", &draw->width) ||
        !ParseU32(values, "rtv_height", &draw->height) ||
        !ParseU32(values, "rtv_ok", &rtv_ok) ||
        !ParseU32(values, "rtv_samples", &rtv_samples) ||
        !ParseU32(values, "ib_format", &ib_format) ||
        !ParseU32(values, "vb_offset", &vb_offset) ||
        !ParseU32(values, "ib_offset", &ib_offset) ||
        !ParseU32(values, "topology", &topology) || !ParseU32(values, "fill", &fill) ||
        !ParseU32(values, "cull", &cull) || !ParseU32(values, "depth", &depth) ||
        !ParseU32(values, "depth_write", &depth_write) ||
        !ParseU32(values, "depth_func", &draw->depth_func) ||
        !ParseU32(values, "dsv_ok", &dsv_ok) || !ParseU32(values, "stencil", &stencil) ||
        !ParseU32(values, "stencil_read", &stencil_read) ||
        !ParseU32(values, "stencil_write", &stencil_write) ||
        !ParseU32(values, "stencil_ref", &stencil_ref) ||
        !ParseU32(values, "front_func", &front_func) ||
        !ParseU32(values, "front_pass", &front_pass) ||
        !ParseU32(values, "front_fail", &front_fail) ||
        !ParseU32(values, "front_zfail", &front_zfail) ||
        !ParseU32(values, "back_func", &back_func) ||
        !ParseU32(values, "back_pass", &back_pass) ||
        !ParseU32(values, "back_fail", &back_fail) ||
        !ParseU32(values, "back_zfail", &back_zfail) ||
        !ParseU32(values, "blend", &blend) ||
        !ParseU32(values, "write_mask", &draw->write_mask) ||
        !ParseU32(values, "src_blend", &draw->src_blend) ||
        !ParseU32(values, "dest_blend", &draw->dest_blend) ||
        !ParseU32(values, "blend_op", &draw->blend_op) ||
        !ParseU32(values, "src_blend_alpha", &draw->src_blend_alpha) ||
        !ParseU32(values, "dest_blend_alpha", &draw->dest_blend_alpha) ||
        !ParseU32(values, "blend_op_alpha", &draw->blend_op_alpha) ||
        !ParseU32(values, "texture_ok", &texture_ok) ||
        !ParseU32(values, "texture_format", &texture_format) ||
        !ParseU32(values, "texture_width", &texture_width) ||
        !ParseU32(values, "texture_height", &texture_height) ||
        !ParseU32(values, "texture_mips", &texture_mips) ||
        !ParseU32(values, "texture_srv_most", &srv_most) ||
        !ParseU32(values, "texture_srv_mips", &srv_mips) ||
        !ParseU32(values, "depth_format", &draw->depth_format) ||
        !ParseU32(values, "depth_width", &draw->depth_width) ||
        !ParseU32(values, "depth_height", &draw->depth_height) ||
        !ParseU32(values, "depth_samples", &draw->depth_samples) ||
        !ParseU32(values, "depth_read_only", &depth_read_only) ||
        !ParseU32(values, "depth_mip_slice", &depth_mip_slice) ||
        !ParseU32(values, "sampler_ok", &sampler_ok) ||
        !ParseU32(values, "sampler_filter", &sampler_filter) ||
        !ParseU32(values, "address_u", &address_u) ||
        !ParseU32(values, "address_v", &address_v) ||
        !ParseU32(values, "address_w", &address_w)) {
        *error = "manifest.txt is missing two-texture UI state";
        return false;
    }
    if (draw->rtv_format != 28 || draw->width == 0 || draw->height == 0 ||
        rtv_ok != 1 || rtv_samples != 1 || ib_format != 57 || vb_offset != 0 ||
        ib_offset != 0 || draw->stride != 60 || draw->base_vertex < 0 ||
        topology != 4 || fill != 3 || cull != 1 || depth != 1 ||
        depth_write != 0 || (draw->depth_func != 7 && draw->depth_func != 8) ||
        dsv_ok != 1 || stencil != 1 ||
        blend != 1 || draw->write_mask != 15 || draw->src_blend != 5 ||
        draw->dest_blend != 6 || draw->blend_op != 1 ||
        draw->src_blend_alpha != 5 || draw->dest_blend_alpha != 6 ||
        draw->blend_op_alpha != 1 || draw->depth_format != 20 ||
        draw->depth_width != draw->width || draw->depth_height != draw->height ||
        draw->depth_samples != 1 || depth_read_only != 0 || depth_mip_slice != 0 ||
        stencil_read != 255 || stencil_write != 255 || stencil_ref != 0 ||
        front_func != 8 || front_pass != 1 || front_fail != 1 || front_zfail != 1 ||
        back_func != 8 || back_pass != 1 || back_fail != 1 || back_zfail != 1 ||
        texture_ok != 1 || (texture_format != 65 && texture_format != 61) ||
        texture_width != 1024 ||
        texture_height != 1024 || texture_mips != 1 || srv_most != 0 ||
        srv_mips != 1 || sampler_ok != 1 || sampler_filter != 0 ||
        address_u != 1 || address_v != 1 || address_w != 1) {
        *error = "two-texture UI state is not supported";
        return false;
    }
    draw->stencil_read_mask = stencil_read;
    draw->stencil_write_mask = stencil_write;
    draw->stencil_ref = stencil_ref;
    draw->sampler_filter = sampler_filter;
    draw->address_u = address_u;
    draw->address_v = address_v;
    draw->address_w = address_w;
    const auto viewport = values.find("viewport");
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &draw->viewport_x,
                 &draw->viewport_y, &draw->viewport_width, &draw->viewport_height) != 4 ||
        draw->viewport_width <= 0.0f || draw->viewport_height <= 0.0f) {
        *error = "manifest.txt has an invalid viewport";
        return false;
    }
    if (!ParseHash(values, "vs", &draw->vs_hash) ||
        !ParseHash(values, "ps", &draw->ps_hash)) {
        *error = "manifest.txt is missing shader hashes";
        return false;
    }

    std::string layout;
    if (!ReadText(root / "input_layout.txt", &layout)) {
        *error = "input_layout.txt is missing";
        return false;
    }
    const uint32_t expected_format[4] = {6, 28, 16, 16};
    const uint32_t expected_offset[4] = {0, 40, 44, 52};
    bool have_attribute[4] = {};
    std::istringstream layout_stream(layout);
    std::string line;
    while (std::getline(layout_stream, line)) {
        const auto element = ParseTokens(line);
        const auto semantic = element.find("semantic");
        if (semantic == element.end()) continue;
        uint32_t index = 0, format = 0, offset = 0, slot = 0, classification = 0;
        ParseU32(element, "semantic_index", &index);
        ParseU32(element, "format", &format);
        ParseU32(element, "offset", &offset);
        ParseU32(element, "slot", &slot);
        ParseU32(element, "classification", &classification);
        uint32_t location = 0xffffffffu;
        if (SemanticIs(semantic->second, "POSITION") && index == 0) location = 0;
        if (SemanticIs(semantic->second, "COLOR") && index == 0) location = 1;
        if (SemanticIs(semantic->second, "TEXCOORD") && index == 0) location = 2;
        if (SemanticIs(semantic->second, "TEXCOORD") && index == 1) location = 3;
        if (location == 0xffffffffu) continue;
        if (slot != 0 || classification != 0 || format != expected_format[location] ||
            offset != expected_offset[location]) {
            *error = "two-texture UI input layout is not supported";
            return false;
        }
        have_attribute[location] = true;
    }
    if (!have_attribute[0] || !have_attribute[1] || !have_attribute[2] ||
        !have_attribute[3]) {
        *error = "two-texture UI draw requires POSITION0/COLOR0/TEXCOORD0/TEXCOORD1";
        return false;
    }
    for (uint32_t location = 0; location < 4; ++location) {
        draw->attributes.push_back(
            {location, 0, expected_offset[location], expected_format[location]});
    }

    std::string vb_text;
    if (!ReadText(root / "vb_slots.txt", &vb_text)) {
        *error = "vb_slots.txt is missing";
        return false;
    }
    bool have_vertex = false;
    std::istringstream vb_stream(vb_text);
    while (std::getline(vb_stream, line)) {
        const auto element = ParseTokens(line);
        uint32_t slot = 0, stride = 0, offset = 0, bytes = 0;
        const auto file = element.find("file");
        if (!ParseU32(element, "slot", &slot) || file == element.end() ||
            !ParseU32(element, "stride", &stride) || !ParseU32(element, "offset", &offset) ||
            !ParseU32(element, "bytes", &bytes) || slot != 0) {
            continue;
        }
        if (stride != 60 || offset != 0 || !SafeCaptureFile(file->second, "vb")) {
            *error = "two-texture UI vertex stream is not supported";
            return false;
        }
        draw->vertex_binding.slot = slot;
        draw->vertex_binding.stride = stride;
        draw->vertex_binding.offset = offset;
        if (!ReadFile(root / file->second, &draw->vertex_binding.data) ||
            draw->vertex_binding.data.size() != bytes) {
            *error = "captured vertex buffer is missing or truncated";
            return false;
        }
        have_vertex = true;
    }
    if (!have_vertex || draw->vertex_binding.stride != 60 ||
        draw->vertex_binding.data.size() < 60) {
        *error = "two-texture UI draw requires one 60-byte vertex stream";
        return false;
    }

    std::string cb_text;
    if (!ReadText(root / "constant_buffers.txt", &cb_text)) {
        *error = "constant_buffers.txt is missing";
        return false;
    }
    const uint64_t vs_sizes[4] = {112, 144, 176, 368};
    bool have_cb[4] = {};
    std::istringstream cb_stream(cb_text);
    while (std::getline(cb_stream, line)) {
        const auto element = ParseTokens(line);
        const auto stage = element.find("stage");
        const auto file = element.find("file");
        uint32_t slot = 0, bytes = 0;
        if (stage == element.end() || file == element.end() ||
            !ParseU32(element, "slot", &slot) || !ParseU32(element, "bytes", &bytes)) {
            continue;
        }
        if (stage->second != "vs" || slot >= 4 || bytes != vs_sizes[slot]) continue;
        if (!SafeCaptureFile(file->second, "vs_cb")) {
            *error = "constant_buffers.txt contains an unsafe file name";
            return false;
        }
        if (!ReadFile(root / file->second, &draw->constant_buffers[slot]) ||
            draw->constant_buffers[slot].size() != bytes) {
            *error = "captured constant buffer is missing or truncated";
            return false;
        }
        have_cb[slot] = true;
    }
    for (bool found : have_cb) {
        if (!found) {
            *error = "two-texture UI draw requires VS CB0-CB3";
            return false;
        }
    }

    std::string texture_text;
    if (!ReadText(root / "texture_slots.txt", &texture_text)) {
        *error = "texture_slots.txt is missing";
        return false;
    }
    bool have_texture[2] = {};
    std::istringstream texture_stream(texture_text);
    while (std::getline(texture_stream, line)) {
        const auto element = ParseTokens(line);
        uint32_t slot = 0, ok = 0, format = 0, width = 0, height = 0, mips = 0;
        uint32_t most = 0, count = 0;
        const auto file = element.find("file");
        const auto chain_file = element.find("chain");
        if (!ParseU32(element, "slot", &slot) || slot >= 2 || file == element.end() ||
            chain_file == element.end() || !ParseU32(element, "ok", &ok) ||
            !ParseU32(element, "format", &format) ||
            !ParseU32(element, "width", &width) || !ParseU32(element, "height", &height) ||
            !ParseU32(element, "mips", &mips) || !ParseU32(element, "srv_most", &most) ||
            !ParseU32(element, "srv_mips", &count)) {
            continue;
        }
        if (ok != 1 || !SafeCaptureFile(file->second, "texture_slot") ||
            !SafeCaptureFile(chain_file->second, "texture_slot")) {
            *error = "captured texture slot is missing or unsafe";
            return false;
        }
        auto& texture = draw->textures[slot];
        texture.format = format;
        texture.width = width;
        texture.height = height;
        texture.mips = mips;
        texture.srv_most = most;
        texture.srv_mips = count;
        const uint64_t mip0_size = LinearMipSize(format, width, height);
        const uint64_t chain_size = LinearChainSize(format, width, height, mips);
        std::vector<uint8_t> base_mip;
        if (chain_size == 0 || mip0_size == 0 ||
            !ReadFile(root / file->second, &base_mip) ||
            base_mip.size() != mip0_size ||
            !ReadFile(root / chain_file->second, &texture.chain) ||
            texture.chain.size() != chain_size) {
            *error = "captured texture chain is missing or truncated";
            return false;
        }
        have_texture[slot] = true;
    }
    if (!have_texture[0] || !have_texture[1]) {
        *error = "two-texture UI draw requires captured texture slots 0 and 1";
        return false;
    }
    if (draw->textures[0].format != texture_format ||
        draw->textures[0].width != texture_width ||
        draw->textures[0].height != texture_height ||
        draw->textures[0].mips != texture_mips ||
        draw->textures[0].srv_most != srv_most ||
        draw->textures[0].srv_mips != srv_mips) {
        *error = "texture_slots.txt disagrees with the manifest texture metadata";
        return false;
    }
    if ((draw->textures[0].format != 65 && draw->textures[0].format != 61) ||
        draw->textures[0].width != 1024 || draw->textures[0].height != 1024 ||
        draw->textures[0].mips != 1 || draw->textures[0].srv_most != 0 ||
        draw->textures[0].srv_mips != 1 || draw->textures[1].format != 28 ||
        draw->textures[1].width != 4 || draw->textures[1].height != 4 ||
        draw->textures[1].mips != 1 || draw->textures[1].srv_most != 0 ||
        draw->textures[1].srv_mips != 1) {
        *error = "two-texture UI draw requires a 1024x1024 A8/R8 atlas and a 4x4 RGBA8 texture";
        return false;
    }

    if (!ReadFile(root / "ib.bin", &draw->index_data) ||
        !ReadFile(root / "depth_before.bin", &draw->depth_before) ||
        !ReadFile(root / "rtv_before.bin", &draw->before) ||
        !ReadFile(root / "rtv_after.bin", &draw->after)) {
        *error = "two-texture UI capture binaries are missing";
        return false;
    }
    const size_t rtv_bytes = static_cast<size_t>(draw->width) * draw->height * 4;
    const size_t depth_bytes = static_cast<size_t>(draw->width) * draw->height * 8;
    if (draw->before.size() != rtv_bytes || draw->after.size() != rtv_bytes ||
        draw->depth_before.size() != depth_bytes ||
        draw->index_data.size() <
            (static_cast<size_t>(draw->start_index) + draw->index_count) * 2) {
        *error = "two-texture UI RTV/depth/index sizes do not match";
        return false;
    }
    uint32_t min_index = 0xffffffffu;
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < draw->index_count; ++i) {
        uint16_t index = 0;
        std::memcpy(&index,
                    draw->index_data.data() +
                        (static_cast<size_t>(draw->start_index) + i) * 2,
                    sizeof(index));
        if (index < min_index) min_index = index;
        if (index > max_index) max_index = index;
    }
    const int64_t lowest_vertex =
        static_cast<int64_t>(draw->base_vertex) + static_cast<int64_t>(min_index);
    const int64_t highest_vertex =
        static_cast<int64_t>(draw->base_vertex) + static_cast<int64_t>(max_index);
    if (lowest_vertex < 0 || highest_vertex < 0 ||
        (static_cast<uint64_t>(highest_vertex) + 1) * draw->stride >
            draw->vertex_binding.data.size()) {
        *error = "captured vertex data does not cover the indexed draw";
        return false;
    }
    return true;
}

bool LoadCapturedAtlyssPreviewDraw(const std::string& directory,
                                   CapturedAtlyssPreviewDraw* draw, std::string* error) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "manifest.txt is missing";
        return false;
    }
    const auto values = ParseTokens(manifest);
    const auto type = values.find("type");
    if (type == values.end() || type->second != "DrawIndexed") {
        *error = "ATLYSS preview replay requires a DrawIndexed capture";
        return false;
    }
    uint32_t stride = 0, ib_format = 0, vb_offset = 0, ib_offset = 0, rtv_ok = 0;
    uint32_t topology = 0, fill = 0, cull = 0, depth = 0, depth_write = 0;
    uint32_t depth_func = 0, dsv_ok = 0, depth_read_only = 0, depth_mip_slice = 0;
    uint32_t stencil = 0, blend = 0, texture_ok = 0, sampler_ok = 0;
    if (!ParseU32(values, "draw_index", &draw->draw_index) ||
        !ParseU32(values, "index_count", &draw->index_count) ||
        !ParseU32(values, "start_index", &draw->start_index) ||
        !ParseI32(values, "base_vertex", &draw->base_vertex) ||
        !ParseU32(values, "stride", &stride) ||
        !ParseU32(values, "rtv_format", &draw->rtv_format) ||
        !ParseU32(values, "rtv_width", &draw->width) ||
        !ParseU32(values, "rtv_height", &draw->height) ||
        !ParseU32(values, "rtv_ok", &rtv_ok) ||
        !ParseU32(values, "rtv_samples", &draw->rtv_samples) ||
        !ParseU32(values, "ib_format", &ib_format) ||
        !ParseU32(values, "vb_offset", &vb_offset) ||
        !ParseU32(values, "ib_offset", &ib_offset) ||
        !ParseU32(values, "topology", &topology) || !ParseU32(values, "fill", &fill) ||
        !ParseU32(values, "cull", &cull) || !ParseU32(values, "depth", &depth) ||
        !ParseU32(values, "depth_write", &depth_write) ||
        !ParseU32(values, "depth_func", &depth_func) ||
        !ParseU32(values, "dsv_ok", &dsv_ok) ||
        !ParseU32(values, "depth_format", &draw->depth_format) ||
        !ParseU32(values, "depth_width", &draw->depth_width) ||
        !ParseU32(values, "depth_height", &draw->depth_height) ||
        !ParseU32(values, "depth_samples", &draw->depth_samples) ||
        !ParseU32(values, "depth_read_only", &depth_read_only) ||
        !ParseU32(values, "depth_mip_slice", &depth_mip_slice) ||
        !ParseU32(values, "stencil", &stencil) || !ParseU32(values, "blend", &blend) ||
        !ParseU32(values, "write_mask", &draw->write_mask) ||
        !ParseU32(values, "texture_ok", &texture_ok) ||
        !ParseU32(values, "sampler_ok", &sampler_ok) ||
        !ParseU32(values, "sampler_filter", &draw->sampler_filter) ||
        !ParseU32(values, "address_u", &draw->address_u) ||
        !ParseU32(values, "address_v", &draw->address_v) ||
        !ParseU32(values, "address_w", &draw->address_w)) {
        *error = "manifest.txt is missing ATLYSS preview state";
        return false;
    }
    uint32_t texture_format = 0, texture_width = 0, texture_height = 0;
    uint32_t texture_mips = 0, srv_most = 0, srv_mips = 0;
    if (!ParseU32(values, "texture_format", &texture_format) ||
        !ParseU32(values, "texture_width", &texture_width) ||
        !ParseU32(values, "texture_height", &texture_height) ||
        !ParseU32(values, "texture_mips", &texture_mips) ||
        !ParseU32(values, "texture_srv_most", &srv_most) ||
        !ParseU32(values, "texture_srv_mips", &srv_mips)) {
        *error = "manifest.txt is missing ATLYSS preview texture metadata";
        return false;
    }
    if (draw->rtv_format != 28 || draw->width == 0 || draw->height == 0 ||
        draw->rtv_samples != 1 || rtv_ok != 1 || stride != 48 || ib_format != 57 ||
        vb_offset != 0 || ib_offset != 0 || topology != 4 || fill != 3 || cull != 3 ||
        depth != 1 || depth_write != 1 || depth_func != 7 || dsv_ok != 1 ||
        draw->depth_format != 55 || draw->depth_width != draw->width ||
        draw->depth_height != draw->height || draw->depth_samples != 1 ||
        depth_read_only != 0 || depth_mip_slice != 0 || stencil != 0 || blend != 0 ||
        draw->write_mask != 15 || texture_ok != 1 || texture_format != 28 ||
        texture_width != 4 || texture_height != 4 || texture_mips != 1 ||
        srv_most != 0 || srv_mips != 1 || sampler_ok != 1 ||
        draw->sampler_filter != 20 || draw->address_u != 1 ||
        draw->address_v != 1 || draw->address_w != 1) {
        *error = "ATLYSS preview state is not supported";
        return false;
    }
    uint32_t front_ccw = 0, depth_bias = 0, scissor_enable = 0;
    float slope_bias = 0.0f, bias_clamp = 0.0f;
    const bool have_raster_fields =
        ParseU32(values, "front_ccw", &front_ccw) &&
        ParseU32(values, "depth_bias", &depth_bias) &&
        ParseF32(values, "slope_bias", &slope_bias) &&
        ParseF32(values, "bias_clamp", &bias_clamp) &&
        ParseU32(values, "scissor", &scissor_enable);
    if (have_raster_fields &&
        (front_ccw != 0 || depth_bias != 0 || slope_bias != 0.0f ||
         bias_clamp != 0.0f || scissor_enable != 0)) {
        *error = "ATLYSS preview rasterizer state is not the captured default";
        return false;
    }
    const auto viewport = values.find("viewport");
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &draw->viewport_x,
                 &draw->viewport_y, &draw->viewport_width, &draw->viewport_height) != 4 ||
        draw->viewport_width <= 0.0f || draw->viewport_height <= 0.0f) {
        *error = "manifest.txt has an invalid viewport";
        return false;
    }
    if (!ParseHash(values, "vs", &draw->vs_hash) ||
        !ParseHash(values, "ps", &draw->ps_hash)) {
        *error = "manifest.txt is missing shader hashes";
        return false;
    }

    std::string layout;
    if (!ReadText(root / "input_layout.txt", &layout)) {
        *error = "input_layout.txt is missing";
        return false;
    }
    const uint32_t expected_format[4] = {6, 6, 16, 28};
    const uint32_t expected_offset[4] = {0, 12, 40, 4};
    const uint32_t expected_slot[4] = {0, 0, 0, 1};
    bool have_attribute[4] = {};
    std::istringstream layout_stream(layout);
    std::string line;
    while (std::getline(layout_stream, line)) {
        const auto element = ParseTokens(line);
        const auto semantic = element.find("semantic");
        if (semantic == element.end()) continue;
        uint32_t index = 0, format = 0, offset = 0, slot = 0, classification = 0;
        ParseU32(element, "semantic_index", &index);
        ParseU32(element, "format", &format);
        ParseU32(element, "offset", &offset);
        ParseU32(element, "slot", &slot);
        ParseU32(element, "classification", &classification);
        uint32_t location = 0xffffffffu;
        if (SemanticIs(semantic->second, "POSITION") && index == 0) location = 0;
        if (SemanticIs(semantic->second, "NORMAL") && index == 0) location = 1;
        if (SemanticIs(semantic->second, "TEXCOORD") && index == 0) location = 2;
        if (SemanticIs(semantic->second, "COLOR") && index == 0) location = 3;
        if (location == 0xffffffffu) continue;
        if (classification != 0 || format != expected_format[location] ||
            offset != expected_offset[location] || slot != expected_slot[location]) {
            *error = "ATLYSS preview input layout is not supported";
            return false;
        }
        have_attribute[location] = true;
    }
    if (!have_attribute[0] || !have_attribute[1] || !have_attribute[2] ||
        !have_attribute[3]) {
        *error = "ATLYSS preview requires POSITION/NORMAL/TEXCOORD0/COLOR0";
        return false;
    }
    for (uint32_t location = 0; location < 4; ++location) {
        draw->attributes.push_back({location, expected_slot[location],
                                    location == 3 ? 0 : expected_offset[location],
                                    expected_format[location]});
    }

    std::string vb_text;
    if (!ReadText(root / "vb_slots.txt", &vb_text)) {
        *error = "vb_slots.txt is missing";
        return false;
    }
    bool have_vb0 = false, have_vb1 = false;
    std::istringstream vb_stream(vb_text);
    while (std::getline(vb_stream, line)) {
        const auto element = ParseTokens(line);
        uint32_t slot = 0, vb_stride = 0, offset = 0, bytes = 0;
        const auto file = element.find("file");
        if (!ParseU32(element, "slot", &slot) || file == element.end() ||
            !ParseU32(element, "stride", &vb_stride) ||
            !ParseU32(element, "offset", &offset) || !ParseU32(element, "bytes", &bytes) ||
            slot > 1) {
            continue;
        }
        if (!SafeCaptureFile(file->second, "vb")) {
            *error = "vb_slots.txt contains an unsafe file name";
            return false;
        }
        auto& binding = draw->vertex_bindings[slot];
        binding.slot = slot;
        binding.stride = vb_stride;
        binding.offset = offset;
        if (!ReadFile(root / file->second, &binding.data) ||
            binding.data.size() != bytes) {
            *error = "captured vertex buffer is missing or truncated";
            return false;
        }
        if (slot == 0) {
            if (vb_stride != 48 || offset != 0) {
                *error = "ATLYSS preview slot 0 vertex stream is not supported";
                return false;
            }
            have_vb0 = true;
        } else {
            if (vb_stride != 0 || offset != 0 || bytes < 8) {
                *error = "ATLYSS preview slot 1 vertex stream is not supported";
                return false;
            }
            have_vb1 = true;
        }
    }
    if (!have_vb0 || !have_vb1) {
        *error = "ATLYSS preview requires vertex slots 0 and 1";
        return false;
    }

    std::string cb_text;
    if (!ReadText(root / "constant_buffers.txt", &cb_text)) {
        *error = "constant_buffers.txt is missing";
        return false;
    }
    const uint64_t vs_sizes[6] = {128, 144, 768, 176, 368, 32};
    const uint64_t ps_sizes[3] = {128, 768, 32};
    bool have_vs_cb[6] = {};
    bool have_ps_cb[3] = {};
    std::istringstream cb_stream(cb_text);
    while (std::getline(cb_stream, line)) {
        const auto element = ParseTokens(line);
        const auto stage = element.find("stage");
        const auto file = element.find("file");
        uint32_t slot = 0, bytes = 0;
        if (stage == element.end() || file == element.end() ||
            !ParseU32(element, "slot", &slot) || !ParseU32(element, "bytes", &bytes)) {
            continue;
        }
        if (stage->second == "vs" && slot < 6 && bytes == vs_sizes[slot]) {
            if (!SafeCaptureFile(file->second, "vs_cb")) {
                *error = "constant_buffers.txt contains an unsafe file name";
                return false;
            }
            if (!ReadFile(root / file->second, &draw->vs_cbs[slot]) ||
                draw->vs_cbs[slot].size() != bytes) {
                *error = "captured VS constant buffer is missing or truncated";
                return false;
            }
            have_vs_cb[slot] = true;
        } else if (stage->second == "ps" && slot < 3 && bytes == ps_sizes[slot]) {
            if (!SafeCaptureFile(file->second, "ps_cb")) {
                *error = "constant_buffers.txt contains an unsafe file name";
                return false;
            }
            if (!ReadFile(root / file->second, &draw->ps_cbs[slot]) ||
                draw->ps_cbs[slot].size() != bytes) {
                *error = "captured PS constant buffer is missing or truncated";
                return false;
            }
            have_ps_cb[slot] = true;
        }
    }
    for (bool found : have_vs_cb) {
        if (!found) {
            *error = "ATLYSS preview requires VS CB0-CB5";
            return false;
        }
    }
    for (bool found : have_ps_cb) {
        if (!found) {
            *error = "ATLYSS preview requires PS CB0-CB2";
            return false;
        }
    }

    std::string texture_text;
    if (!ReadText(root / "texture_slots.txt", &texture_text)) {
        *error = "texture_slots.txt is missing";
        return false;
    }
    bool have_texture = false;
    std::istringstream texture_stream(texture_text);
    while (std::getline(texture_stream, line)) {
        const auto element = ParseTokens(line);
        uint32_t slot = 0, ok = 0, format = 0, width = 0, height = 0, mips = 0;
        uint32_t most = 0, count = 0;
        const auto file = element.find("file");
        const auto chain_file = element.find("chain");
        if (!ParseU32(element, "slot", &slot) || slot != 0 || file == element.end() ||
            chain_file == element.end() || !ParseU32(element, "ok", &ok) ||
            !ParseU32(element, "format", &format) ||
            !ParseU32(element, "width", &width) || !ParseU32(element, "height", &height) ||
            !ParseU32(element, "mips", &mips) || !ParseU32(element, "srv_most", &most) ||
            !ParseU32(element, "srv_mips", &count)) {
            continue;
        }
        if (ok != 1 || !SafeCaptureFile(file->second, "texture_slot") ||
            !SafeCaptureFile(chain_file->second, "texture_slot")) {
            *error = "captured texture slot is missing or unsafe";
            return false;
        }
        auto& texture = draw->texture;
        texture.format = format;
        texture.width = width;
        texture.height = height;
        texture.mips = mips;
        texture.srv_most = most;
        texture.srv_mips = count;
        const uint64_t chain_size = LinearChainSize(format, width, height, mips);
        std::vector<uint8_t> base_mip;
        if (chain_size == 0 || !ReadFile(root / file->second, &base_mip) ||
            base_mip.size() != 64 ||
            !ReadFile(root / chain_file->second, &texture.chain) ||
            texture.chain.size() != chain_size) {
            *error = "captured texture chain is missing or truncated";
            return false;
        }
        have_texture = true;
    }
    if (!have_texture || draw->texture.format != 28 || draw->texture.width != 4 ||
        draw->texture.height != 4 || draw->texture.mips != 1 ||
        draw->texture.srv_most != 0 || draw->texture.srv_mips != 1) {
        *error = "ATLYSS preview requires the captured 4x4 RGBA8 texture";
        return false;
    }

    if (!ReadFile(root / "ib.bin", &draw->index_data) ||
        !ReadFile(root / "depth_before.bin", &draw->depth_before) ||
        !ReadFile(root / "rtv_before.bin", &draw->before) ||
        !ReadFile(root / "rtv_after.bin", &draw->after)) {
        *error = "ATLYSS preview capture binaries are missing";
        return false;
    }
    const size_t rtv_bytes = static_cast<size_t>(draw->width) * draw->height * 4;
    const size_t depth_bytes = static_cast<size_t>(draw->width) * draw->height * 2;
    if (draw->rtv_samples != 1 || draw->before.size() != rtv_bytes ||
        draw->after.size() != rtv_bytes || draw->depth_before.size() != depth_bytes ||
        draw->index_data.size() <
            (static_cast<size_t>(draw->start_index) + draw->index_count) * 2) {
        *error = "ATLYSS preview RTV/depth/index sizes do not match";
        return false;
    }
    uint32_t max_index = 0;
    for (uint32_t i = 0; i < draw->index_count; ++i) {
        uint16_t index = 0;
        std::memcpy(&index,
                    draw->index_data.data() +
                        (static_cast<size_t>(draw->start_index) + i) * 2,
                    sizeof(index));
        if (index > max_index) max_index = index;
    }
    const int64_t highest_vertex =
        static_cast<int64_t>(draw->base_vertex) + static_cast<int64_t>(max_index);
    if (draw->base_vertex < 0 || highest_vertex < 0 ||
        (static_cast<uint64_t>(highest_vertex) + 1) * 48 >
            draw->vertex_bindings[0].data.size() ||
        static_cast<uint64_t>(highest_vertex) + 1 > 4096) {
        *error = "captured vertex data does not cover the indexed draw";
        return false;
    }
    const uint32_t color_vertices = static_cast<uint32_t>(highest_vertex) + 1;
    std::vector<uint8_t> color_data(static_cast<size_t>(color_vertices) * 4);
    for (uint32_t i = 0; i < color_vertices; ++i) {
        std::memcpy(color_data.data() + i * 4,
                    draw->vertex_bindings[1].data.data() + 4, 4);
    }
    draw->vertex_bindings[1].stride = 4;
    draw->vertex_bindings[1].offset = 0;
    draw->vertex_bindings[1].data = std::move(color_data);
    return true;
}

bool LoadCapturedStencilClearDraw(const std::string& directory,
                                  CapturedStencilClearDraw* draw, std::string* error,
                                  bool allow_static) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "manifest.txt is missing";
        return false;
    }
    const auto values = ParseTokens(manifest);
    const auto type = values.find("type");
    if (type == values.end() || type->second != "Draw") {
        *error = "stencil replay requires the captured fullscreen Draw";
        return false;
    }
    uint32_t stride = 0, vb_bytes = 0, input_elements = 0, rtv_ok = 1;
    uint32_t depth = 0, depth_write = 0, depth_func = 0, dsv_ok = 0;
    uint32_t depth_samples = 0, depth_read_only = 0, depth_mip_slice = 0;
    uint32_t stencil = 0, fill = 0, cull = 0, topology = 0, scissor_enable = 1;
    if (!ParseU32(values, "draw_index", &draw->draw_index) ||
        !ParseU32(values, "vertex_count", &draw->vertex_count) ||
        !ParseU32(values, "start_vertex", &draw->start_vertex) ||
        !ParseU32(values, "stride", &stride) ||
        !ParseU32(values, "vb_bytes", &vb_bytes) ||
        !ParseU32(values, "input_elements", &input_elements) ||
        !ParseU32(values, "rtv_ok", &rtv_ok) ||
        !ParseU32(values, "depth", &depth) ||
        !ParseU32(values, "depth_write", &depth_write) ||
        !ParseU32(values, "depth_func", &depth_func) ||
        !ParseU32(values, "dsv_ok", &dsv_ok) ||
        !ParseU32(values, "depth_format", &draw->depth_format) ||
        !ParseU32(values, "depth_width", &draw->width) ||
        !ParseU32(values, "depth_height", &draw->height) ||
        !ParseU32(values, "depth_samples", &depth_samples) ||
        !ParseU32(values, "depth_read_only", &depth_read_only) ||
        !ParseU32(values, "depth_mip_slice", &depth_mip_slice) ||
        !ParseU32(values, "stencil", &stencil) ||
        !ParseU32(values, "stencil_read", &draw->stencil_read_mask) ||
        !ParseU32(values, "stencil_write", &draw->stencil_write_mask) ||
        !ParseU32(values, "stencil_ref", &draw->stencil_ref) ||
        !ParseU32(values, "stencil_read_only", &draw->stencil_read_only) ||
        !ParseU32(values, "sample_mask", &draw->sample_mask) ||
        !ParseU32(values, "front_func", &draw->front_func) ||
        !ParseU32(values, "front_pass", &draw->front_pass) ||
        !ParseU32(values, "front_fail", &draw->front_fail) ||
        !ParseU32(values, "front_zfail", &draw->front_zfail) ||
        !ParseU32(values, "back_func", &draw->back_func) ||
        !ParseU32(values, "back_pass", &draw->back_pass) ||
        !ParseU32(values, "back_fail", &draw->back_fail) ||
        !ParseU32(values, "back_zfail", &draw->back_zfail) ||
        !ParseU32(values, "fill", &fill) || !ParseU32(values, "cull", &cull) ||
        !ParseU32(values, "topology", &topology) ||
        !ParseU32(values, "scissor", &scissor_enable)) {
        *error = "manifest.txt is missing stencil-clear state";
        return false;
    }
    if (draw->vertex_count != 3 || draw->start_vertex != 0 || stride != 0 ||
        vb_bytes != 0 || input_elements != 0 || rtv_ok != 0 || depth != 1 ||
        depth_write != 0 || depth_func != 8 || dsv_ok != 1 ||
        draw->depth_format != 20 || draw->width == 0 || draw->height == 0 ||
        draw->width > 8192 || draw->height > 8192 || depth_samples != 1 ||
        depth_read_only != 0 || depth_mip_slice != 0 || stencil != 1 ||
        draw->front_func != 3 || draw->front_pass != 2 || draw->front_fail != 1 ||
        draw->front_zfail != 1 || draw->back_func != 3 ||
        draw->back_pass != 2 || draw->back_fail != 1 || draw->back_zfail != 1 ||
        fill != 3 || cull != 1) {
        *error = "stencil-clear state is not supported";
        return false;
    }
    if (draw->width != 1920 || draw->height != 1200) {
        *error = "stencil replay requires the captured 1920x1200 target";
        return false;
    }
    if (topology != 4) {
        *error = "stencil replay requires triangle-list topology";
        return false;
    }
    if (scissor_enable != 0) {
        *error = "stencil replay requires scissor disabled";
        return false;
    }
    if (draw->stencil_read_mask != 0x12 || draw->stencil_write_mask != 0x12) {
        *error = "stencil replay requires read/write mask 0x12";
        return false;
    }
    if (draw->stencil_ref != 16) {
        *error = "stencil replay requires reference 16";
        return false;
    }
    if (draw->stencil_read_only != 0) {
        *error = "stencil replay requires writable stencil";
        return false;
    }
    if (draw->sample_mask != 0xFFFFFFFFu) {
        *error = "stencil replay requires the full sample mask";
        return false;
    }
    draw->topology = topology;
    draw->scissor_enable = scissor_enable;
    draw->depth_width = draw->width;
    draw->depth_height = draw->height;
    const auto viewport = values.find("viewport");
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &draw->viewport_x,
                 &draw->viewport_y, &draw->viewport_width, &draw->viewport_height) != 4 ||
        !std::isfinite(draw->viewport_x) || !std::isfinite(draw->viewport_y) ||
        !std::isfinite(draw->viewport_width) ||
        !std::isfinite(draw->viewport_height) || draw->viewport_width <= 0.0f ||
        draw->viewport_height <= 0.0f || draw->viewport_width > 8192.0f ||
        draw->viewport_height > 8192.0f || std::fabs(draw->viewport_x) > 8192.0f ||
        std::fabs(draw->viewport_y) > 8192.0f) {
        *error = "manifest.txt has an invalid or out-of-range viewport";
        return false;
    }
    if (draw->viewport_x != 0.0f || draw->viewport_y != 0.0f ||
        draw->viewport_width != static_cast<float>(draw->width) ||
        draw->viewport_height != static_cast<float>(draw->height)) {
        *error = "stencil replay requires the captured full-target viewport";
        return false;
    }
    if (!ParseHash(values, "vs", &draw->vs_hash) ||
        !ParseHash(values, "ps", &draw->ps_hash)) {
        *error = "manifest.txt is missing shader hashes";
        return false;
    }
    constexpr const char* kStencilVsHash = "0x98109168e808bc85";
    constexpr const char* kStencilPsHash = "0x6d792fb83abb726c";
    if (draw->vs_hash != kStencilVsHash || draw->ps_hash != kStencilPsHash) {
        *error = "stencil replay requires the captured Lethal Company VS/PS pair";
        return false;
    }
    std::string rtv_probe;
    if (!ReadText(root / "rtv_probe.txt", &rtv_probe) ||
        rtv_probe.find("no_render_target") == std::string::npos) {
        *error = "stencil replay requires a draw with no color render target";
        return false;
    }
    if (!ReadFile(root / "depth_before.bin", &draw->depth_before) ||
        !ReadFile(root / "depth_after.bin", &draw->depth_after)) {
        *error = "stencil depth buffers are missing";
        return false;
    }
    const size_t depth_bytes = static_cast<size_t>(draw->width) * draw->height * 8;
    if (draw->depth_before.size() != depth_bytes ||
        draw->depth_after.size() != depth_bytes) {
        *error = "stencil depth buffers do not match the captured target";
        return false;
    }
    draw->stencil_before = PackStencilAspect(draw->depth_format, draw->width,
                                              draw->height, draw->depth_before);
    draw->stencil_after = PackStencilAspect(draw->depth_format, draw->width,
                                             draw->height, draw->depth_after);
    if (draw->stencil_before.empty() || draw->stencil_after.empty()) {
        *error = "stencil capture stencil planes are empty";
        return false;
    }
    if (draw->stencil_before == draw->stencil_after && !allow_static) {
        *error = "stencil capture did not change the stencil buffer";
        return false;
    }
    return true;
}

struct LiveBufferOffsets {
    uint64_t bundle_size = 0;
    uint32_t vb_offset = 0;
    uint32_t vb_size = 0;
    uint32_t ib_offset = 0;
    uint32_t ib_size = 0;
    uint32_t cb0_offset = 0;
    uint32_t cb0_size = 0;
    uint32_t cb1_offset = 0;
    uint32_t cb1_size = 0;
    uint32_t cb2_offset = 0;
    uint32_t cb2_size = 0;
};

CapturedDrawRenderResult RenderCapturedDrawVulkan(
    const CapturedDrawData& draw, const std::vector<uint8_t>& vs_spirv,
    const std::vector<uint8_t>& ps_spirv, bool validation,
    HANDLE shared_texture = nullptr, uint32_t shared_width = 0,
    uint32_t shared_height = 0, bool shared_keyed_mutex = false,
    uint64_t required_luid = 0, bool has_required_luid = false,
    GpuChecksum* gpu_checksum_output = nullptr,
    bool external_backend_shaders = false, HANDLE flag_texture = nullptr,
    const GpuChecksum* expected_checksum = nullptr,
    HANDLE before_texture = nullptr,
    HANDLE bundle_texture = nullptr, uint32_t bundle_width = 0,
    uint32_t bundle_height = 0,
    const LiveBufferOffsets* live_offsets = nullptr, int gpu_index = -1,
    uint32_t tile_index = 0, uint32_t tile_count = 1) {
    CapturedDrawRenderResult result;
    g_last_validation_error_count.store(0);
    g_last_validation_enabled.store(-1);
    g_last_denorm_fallback.store(false);
    vk::Loader loader;
    std::string error;
    if (!loader.Initialize(&error)) {
        result.error = error;
        return result;
    }
    vk::Instance::Options instance_options;
    instance_options.enable_validation = validation;
    instance_options.enable_debug_messages = validation;
    instance_options.request_vulkan_1_3 = external_backend_shaders;
    auto instance = vk::Instance::Create(loader, instance_options, &error);
    if (!instance) {
        result.error = error;
        return result;
    }
    if (external_backend_shaders &&
        instance->api_version() < VK_API_VERSION_1_3) {
        result.error = "Vulkan 1.3 instance support is required for the external backend";
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_note = std::string(instance->validation_note());
    g_last_validation_enabled.store(result.validation_enabled ? 1 : 0);
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = nullptr;
    if (has_required_luid) {
        for (const auto& gpu : gpus) {
            if (!gpu.has_device_luid || gpu.device_luid != required_luid) {
                continue;
            }
            if (gpu.usable_for_benchmark()) {
                selected = &gpu;
                break;
            }
        }
    } else {
        // The GPU index follows the same usable-device order as
        // `vultra_bench --list-gpus`.
        selected = SelectReplayGpu(gpus, gpu_index, &error);
    }
    if (selected == nullptr) {
        result.error = has_required_luid ? "no usable Vulkan GPU matches the D3D11 adapter LUID"
                                         : error;
        return result;
    }
    result.gpu_name = selected->name;
    // Parallel tiles render concurrently; the last-GPU diagnostic is a plain
    // string and must not be written from several threads.
    if (tile_count == 1) g_last_gpu_name = result.gpu_name;
    auto device = vk::Device::Create(loader, *selected, validation, &error,
                                     shared_texture != nullptr, false, false,
                                     shared_keyed_mutex, external_backend_shaders);
    if (!device) {
        result.error = error;
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();

    // The external path re-maps captured input elements onto the VS input
    // locations; both start as the captured legacy layout.
    std::vector<CapturedVertexAttribute> mapped_attributes = draw.attributes;
    std::vector<CapturedVertexBinding> mapped_bindings = draw.vertex_bindings;

    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule ps = VK_NULL_HANDLE;
    vk::ImageAllocation color_image;
    std::array<vk::ImageAllocation, 3> extra_color_images;
    std::array<vk::ImageAllocation, 8> texture_images;
    vk::ImageAllocation depth_image;
    vk::BufferAllocation color_upload;
    std::array<vk::BufferAllocation, 3> extra_color_uploads;
    std::array<vk::BufferAllocation, 8> texture_uploads;
    vk::BufferAllocation depth_upload;
    vk::BufferAllocation depth_readback;
    vk::BufferAllocation stencil_upload;
    vk::BufferAllocation stencil_readback;
    vk::BufferAllocation readback;
    std::array<vk::BufferAllocation, 3> extra_readbacks;
    std::array<vk::BufferAllocation, 16> vertex_buffers;
    vk::BufferAllocation index_buffer;
    vk::BufferAllocation uniform0;
    vk::BufferAllocation uniform1;
    vk::BufferAllocation uniform2;
    vk::BufferAllocation uniform3;
    std::array<vk::BufferAllocation, 4> uniform_ps;
    std::array<VkSampler, 8> samplers{};
    VkDescriptorSetLayout ubo_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout texture_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkImage shared_image = VK_NULL_HANDLE;
    VkDeviceMemory shared_memory = VK_NULL_HANDLE;
    VkShaderModule checksum_shader = VK_NULL_HANDLE;
    VkDescriptorSetLayout checksum_layout = VK_NULL_HANDLE;
    VkPipelineLayout checksum_pipeline_layout = VK_NULL_HANDLE;
    VkPipeline checksum_pipeline = VK_NULL_HANDLE;
    VkDescriptorPool checksum_pool = VK_NULL_HANDLE;
    VkDescriptorSet checksum_set = VK_NULL_HANDLE;
    vk::BufferAllocation checksum_source;
    vk::BufferAllocation checksum_result;
    vk::BufferAllocation checksum_readback;
    VkImage flag_image = VK_NULL_HANDLE;
    VkDeviceMemory flag_memory = VK_NULL_HANDLE;
    VkImage before_image = VK_NULL_HANDLE;
    VkDeviceMemory before_memory = VK_NULL_HANDLE;
    VkImage bundle_image = VK_NULL_HANDLE;
    VkDeviceMemory bundle_image_memory = VK_NULL_HANDLE;
    vk::BufferAllocation live_bundle;
    const bool use_live_before = before_texture != nullptr;
    const bool use_live_resources =
        bundle_texture != nullptr && live_offsets != nullptr &&
        bundle_width > 0 && bundle_height > 0;
    if (use_live_resources) {
        const auto in_bundle = [&](uint32_t offset, uint64_t size) {
            return size > 0 &&
                   static_cast<uint64_t>(offset) + size <= live_offsets->bundle_size;
        };
        if (live_offsets->bundle_size !=
            static_cast<uint64_t>(bundle_width) * bundle_height) {
            result.error = "the live resource bundle extent does not match its size";
            return result;
        }
        if (live_offsets->vb_size < draw.vertex_bindings[0].data.size() ||
            live_offsets->ib_size < draw.index_data.size() ||
            live_offsets->cb0_size < draw.constant_buffers[0].size() ||
            live_offsets->cb1_size < draw.constant_buffers[1].size() ||
            live_offsets->cb2_size < draw.constant_buffers[2].size() ||
            !in_bundle(live_offsets->vb_offset, live_offsets->vb_size) ||
            !in_bundle(live_offsets->ib_offset, live_offsets->ib_size) ||
            !in_bundle(live_offsets->cb0_offset, live_offsets->cb0_size) ||
            !in_bundle(live_offsets->cb1_offset, live_offsets->cb1_size) ||
            !in_bundle(live_offsets->cb2_offset, live_offsets->cb2_size)) {
            result.error = "the live resource bundle is smaller than the capture";
            return result;
        }
    }
    VkShaderModule flag_shader = VK_NULL_HANDLE;
    VkDescriptorSetLayout flag_layout = VK_NULL_HANDLE;
    VkPipelineLayout flag_pipeline_layout = VK_NULL_HANDLE;
    VkPipeline flag_pipeline = VK_NULL_HANDLE;
    VkDescriptorPool flag_pool = VK_NULL_HANDLE;
    VkDescriptorSet flag_set = VK_NULL_HANDLE;
    vk::BufferAllocation flag_result;
    const bool use_flag = flag_texture != nullptr && expected_checksum != nullptr;
    const bool use_gpu_checksum = gpu_checksum_output != nullptr || use_flag;
    const bool need_checksum_readback = gpu_checksum_output != nullptr;

    // Every allocation below is released through this single cleanup path.
    // Early returns after any resource creation must call cleanup().
    const auto cleanup = [&]() {
        if (checksum_pipeline != VK_NULL_HANDLE) {
            fn.vkDestroyPipeline(handle, checksum_pipeline, nullptr);
        }
        if (checksum_pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, checksum_pipeline_layout, nullptr);
        }
        if (checksum_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, checksum_layout, nullptr);
        }
        if (checksum_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, checksum_pool, nullptr);
        }
        if (checksum_shader != VK_NULL_HANDLE) {
            fn.vkDestroyShaderModule(handle, checksum_shader, nullptr);
        }
        device->DestroyBuffer(checksum_source);
        device->DestroyBuffer(checksum_result);
        device->DestroyBuffer(checksum_readback);
        device->DestroyBuffer(flag_result);
        if (flag_pipeline != VK_NULL_HANDLE) {
            fn.vkDestroyPipeline(handle, flag_pipeline, nullptr);
        }
        if (flag_pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, flag_pipeline_layout, nullptr);
        }
        if (flag_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, flag_layout, nullptr);
        }
        if (flag_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, flag_pool, nullptr);
        }
        if (flag_shader != VK_NULL_HANDLE) {
            fn.vkDestroyShaderModule(handle, flag_shader, nullptr);
        }
        if (flag_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, flag_image, nullptr);
        }
        if (flag_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, flag_memory, nullptr);
        }
        if (before_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, before_image, nullptr);
        }
        if (before_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, before_memory, nullptr);
        }
        if (bundle_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, bundle_image, nullptr);
        }
        if (bundle_image_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, bundle_image_memory, nullptr);
        }
        if (live_bundle.buffer != VK_NULL_HANDLE) {
            device->DestroyBuffer(live_bundle);
        }
        if (pipeline != VK_NULL_HANDLE) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        }
        if (ubo_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, ubo_layout, nullptr);
        }
        if (texture_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, texture_layout, nullptr);
        }
        if (pool != VK_NULL_HANDLE) fn.vkDestroyDescriptorPool(handle, pool, nullptr);
        if (framebuffer != VK_NULL_HANDLE) fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        if (render_pass != VK_NULL_HANDLE) fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        for (const VkSampler created : samplers) {
            if (created != VK_NULL_HANDLE) {
                fn.vkDestroySampler(handle, created, nullptr);
            }
        }
        if (shared_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, shared_image, nullptr);
        }
        if (shared_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, shared_memory, nullptr);
        }
        device->DestroyImage(color_image);
        for (auto& image : extra_color_images) device->DestroyImage(image);
        for (auto& image : texture_images) device->DestroyImage(image);
        device->DestroyImage(depth_image);
        device->DestroyBuffer(color_upload);
        for (auto& buffer : extra_color_uploads) device->DestroyBuffer(buffer);
        for (auto& buffer : texture_uploads) device->DestroyBuffer(buffer);
        device->DestroyBuffer(depth_upload);
        device->DestroyBuffer(depth_readback);
        device->DestroyBuffer(stencil_upload);
        device->DestroyBuffer(stencil_readback);
        device->DestroyBuffer(readback);
        for (auto& buffer : extra_readbacks) device->DestroyBuffer(buffer);
        for (auto& buffer : vertex_buffers) device->DestroyBuffer(buffer);
        device->DestroyBuffer(index_buffer);
        device->DestroyBuffer(uniform0);
        device->DestroyBuffer(uniform1);
        device->DestroyBuffer(uniform2);
        device->DestroyBuffer(uniform3);
        for (auto& buffer : uniform_ps) device->DestroyBuffer(buffer);
        if (vs != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, ps, nullptr);
    };

    bool rt_srgb = false;
    const VkFormat rt_format = ToVkFormat(draw.rtv_format, &rt_srgb);
    if (rt_format == VK_FORMAT_UNDEFINED) {
        result.error = "captured RTV or texture format is not supported";
        return result;
    }
    for (const auto& texture : draw.textures) {
        bool texture_srgb = false;
        if (ToVkFormat(texture.format, &texture_srgb) == VK_FORMAT_UNDEFINED) {
            result.error = "captured RTV or texture format is not supported";
            return result;
        }
    }
    if (ToVkBlend(draw.src_blend) == VK_BLEND_FACTOR_MAX_ENUM ||
        ToVkBlend(draw.dest_blend) == VK_BLEND_FACTOR_MAX_ENUM ||
        ToVkBlend(draw.src_blend_alpha) == VK_BLEND_FACTOR_MAX_ENUM ||
        ToVkBlend(draw.dest_blend_alpha) == VK_BLEND_FACTOR_MAX_ENUM ||
        ToVkBlendOp(draw.blend_op) == VK_BLEND_OP_MAX_ENUM ||
        ToVkBlendOp(draw.blend_op_alpha) == VK_BLEND_OP_MAX_ENUM) {
        result.error = "captured blend state is not supported";
        return result;
    }

    ExternalStageBindingCounts vs_resource_counts;
    ExternalStageBindingCounts ps_resource_counts;
    std::vector<uint8_t> vs_module = vs_spirv;
    std::vector<uint8_t> ps_module = ps_spirv;
    if (external_backend_shaders) {
        bool vs_remapped = false;
        if (!CanonicalizeExternalVertexBindings(&vs_module, &vs_resource_counts,
                                                &vs_remapped)) {
            result.error = "the external VS descriptor layout cannot be replayed";
            cleanup();
            return result;
        }
        std::vector<ExternalVertexInput> vs_inputs;
        std::string input_error;
        if (!EnumerateExternalVertexInputs(vs_module, &vs_inputs,
                                           &input_error)) {
            result.error = "the external VS input signature could not be read: " +
                           input_error;
            cleanup();
            return result;
        }
        // Match each VS input (by semantic name) to a captured input element
        // and bind that element's slot/offset/format at the VS location.
        mapped_attributes.clear();
        for (auto& binding : mapped_bindings) binding.step_rate = 0;
        for (const auto& input : vs_inputs) {
            std::string semantic;
            uint32_t semantic_index = 0;
            if (!ParseSemanticName(input.name, &semantic, &semantic_index)) {
                result.error = "the external VS input name is not a semantic: " +
                               input.name;
                cleanup();
                return result;
            }
            const CapturedInputElement* match = nullptr;
            for (const auto& element : draw.input_elements) {
                if (element.semantic_index == semantic_index &&
                    SemanticIs(element.semantic, semantic.c_str())) {
                    if (match != nullptr) {
                        result.error =
                            "the input layout has duplicate semantic elements";
                        cleanup();
                        return result;
                    }
                    match = &element;
                }
            }
            if (match == nullptr) {
                // OpenGL attributes have locations, not semantics; a layout
                // written as ATTRIB/<location> is matched by location.
                for (const auto& element : draw.input_elements) {
                    if (SemanticIs(element.semantic, "ATTRIB") &&
                        element.semantic_index == input.location) {
                        match = &element;
                        break;
                    }
                }
            }
            if (match == nullptr) {
                result.error =
                    "the external VS input has no captured element: " +
                    input.name;
                cleanup();
                return result;
            }
            if (input.location > 3) {
                result.error =
                    "the external VS input location exceeds 3: " + input.name;
                cleanup();
                return result;
            }
            bool binding_found = false;
            for (auto& binding : mapped_bindings) {
                if (binding.slot != match->slot) continue;
                binding_found = true;
                if (binding.step_rate != 0 &&
                    binding.step_rate != (match->classification == 0 ? 1u : 2u)) {
                    result.error =
                        "a vertex slot mixes per-vertex and per-instance data";
                    cleanup();
                    return result;
                }
                binding.step_rate = match->classification == 0 ? 1u : 2u;
            }
            if (!binding_found) {
                result.error = "the external VS input references a slot without data";
                cleanup();
                return result;
            }
            mapped_attributes.push_back(
                {input.location, match->slot, match->offset, match->format});
        }
        // Every bound attribute must be inside its slot's stride and the
        // indexed draw must stay within the captured slot data.
        const uint32_t index_stride = draw.ib_format == 42 ? 4u : 2u;
        uint32_t max_index = 0;
        if (draw.indexed) {
            for (uint32_t i = 0; i < draw.index_count; ++i) {
                const size_t position =
                    (static_cast<size_t>(draw.start_index) + i) * index_stride;
                uint32_t index = 0;
                if (index_stride == 4) {
                    std::memcpy(&index, draw.index_data.data() + position, 4);
                } else {
                    uint16_t short_index = 0;
                    std::memcpy(&short_index, draw.index_data.data() + position, 2);
                    index = short_index;
                }
                if (index > max_index) max_index = index;
            }
        } else {
            max_index = draw.start_index + draw.index_count - 1;
        }
        const int64_t highest_vertex =
            static_cast<int64_t>(draw.base_vertex) + static_cast<int64_t>(max_index);
        if (highest_vertex < 0) {
            result.error = "the indexed draw has a negative vertex index";
            cleanup();
            return result;
        }
        for (const auto& attribute : mapped_attributes) {
            const CapturedVertexBinding* binding = nullptr;
            for (const auto& candidate : mapped_bindings) {
                if (candidate.slot == attribute.binding) binding = &candidate;
            }
            const bool covered =
                binding != nullptr &&
                (binding->stride == 0
                     ? static_cast<uint64_t>(attribute.offset) + 16 <=
                           binding->data.size()
                     : attribute.offset < binding->stride &&
                           (static_cast<uint64_t>(highest_vertex) + 1) *
                                   binding->stride <=
                               binding->data.size());
            if (!covered) {
                result.error =
                    "captured vertex data does not cover the indexed draw";
                cleanup();
                return result;
            }
        }
        bool ps_remapped = false;
        if (!CanonicalizeExternalPixelBindings(&ps_module, &ps_resource_counts,
                                               &ps_remapped)) {
            result.error = "the external PS descriptor layout cannot be replayed";
            cleanup();
            return result;
        }
        for (uint32_t reg = 0; reg < 4; ++reg) {
            if ((vs_resource_counts.uniform_mask & (1u << reg)) == 0) continue;
            if (draw.constant_buffers[reg].size() <
                vs_resource_counts.required_uniform_bytes[reg]) {
                result.error =
                    "a captured VS constant buffer is missing or too small";
                cleanup();
                return result;
            }
        }
        if ((ps_resource_counts.uniform_mask & 1u) != 0 &&
            draw.ps_constant_buffer.size() <
                ps_resource_counts.required_uniform_bytes[0]) {
            result.error =
                "the captured PS constant buffer is missing or too small";
            cleanup();
            return result;
        }
        if (!device->supports_denorm_flush_f32()) {
            bool vs_changed = false;
            bool ps_changed = false;
            if (!StripDenormFlushToZero32(&vs_module, &vs_changed) ||
                !StripDenormFlushToZero32(&ps_module, &ps_changed)) {
                result.error = "external SPIR-V denorm fix-up failed";
                cleanup();
                return result;
            }
            result.denorm_fallback = vs_changed || ps_changed;
            g_last_denorm_fallback.store(result.denorm_fallback);
            if (result.denorm_fallback) {
                log::Write(log::Level::Warn, "vulkan",
                           "stripped unsupported 32-bit DenormFlushToZero from "
                           "external draw SPIR-V");
            }
        }
    }
    vs = device->CreateShaderModule(vs_module.data(), vs_module.size(), &error);
    ps = device->CreateShaderModule(ps_module.data(), ps_module.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.error = error.empty() ? "vkCreateShaderModule failed" : error;
        cleanup();
        return result;
    }

    color_image = device->CreateImage2D(
        draw.width, draw.height, rt_format,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    for (size_t slot = 1; slot < draw.targets.size(); ++slot) {
        extra_color_images[slot - 1] = device->CreateImage2D(
            draw.targets[slot].width, draw.targets[slot].height, rt_format,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, &error);
    }
    // A8_UNORM requires VK_KHR_maintenance5 in Vulkan; expand the captured
    // alpha-only texels to RGBA8 with (0,0,0,A) so sampling matches D3D11.
    std::array<VkFormat, 8> texture_vk_formats{};
    std::array<std::vector<uint8_t>, 8> texture_upload_data;
    for (size_t i = 0; i < draw.textures.size(); ++i) {
        if (draw.textures[i].format == 65 && draw.textures[i].mips == 1) {
            texture_vk_formats[i] = VK_FORMAT_R8G8B8A8_UNORM;
            const size_t pixels =
                static_cast<size_t>(draw.textures[i].width) *
                draw.textures[i].height;
            texture_upload_data[i].resize(pixels * 4);
            for (size_t p = 0; p < pixels; ++p) {
                texture_upload_data[i][p * 4 + 0] = 0;
                texture_upload_data[i][p * 4 + 1] = 0;
                texture_upload_data[i][p * 4 + 2] = 0;
                texture_upload_data[i][p * 4 + 3] = draw.textures[i].data[p];
            }
        } else {
            bool texture_srgb = false;
            texture_vk_formats[i] =
                ToVkFormat(draw.textures[i].format, &texture_srgb);
            texture_upload_data[i] = draw.textures[i].data;
        }
        texture_images[i] = device->CreateImage2D(
            draw.textures[i].width, draw.textures[i].height,
            texture_vk_formats[i],
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, &error, true, draw.textures[i].mips,
            draw.textures[i].array, draw.textures[i].cube,
            draw.textures[i].depth, draw.textures[i].arrayed);
    }
    std::vector<uint8_t> depth_data;
    std::vector<uint8_t> stencil_data;
    if (draw.has_depth) {
        if (draw.depth_format != 20) {
            result.error =
                "captured depth format is not supported by the generic replay";
            cleanup();
            return result;
        }
        depth_image = device->CreateImage2D(
            draw.depth_width, draw.depth_height, VK_FORMAT_D32_SFLOAT_S8_UINT,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, &error);
        depth_data = PackDepthAspect(draw.depth_format, draw.depth_width,
                                     draw.depth_height, draw.depth_before);
        if (depth_data.empty()) {
            result.error = "captured depth aspect could not be packed";
            cleanup();
            return result;
        }
        depth_readback = device->CreateBuffer(
            static_cast<uint64_t>(draw.depth_width) * draw.depth_height * 4,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        if (draw.stencil_enable != 0) {
            stencil_data = PackStencilAspect(draw.depth_format, draw.depth_width,
                                             draw.depth_height, draw.depth_before);
            if (stencil_data.empty()) {
                result.error = "captured stencil aspect could not be packed";
                cleanup();
                return result;
            }
            stencil_upload = device->CreateBuffer(
                stencil_data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
            stencil_readback = device->CreateBuffer(
                static_cast<uint64_t>(draw.depth_width) * draw.depth_height,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
        }
    }
    if (!use_live_before) {
        color_upload = device->CreateBuffer(
            draw.before.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    for (size_t i = 0; i < draw.textures.size(); ++i) {
        texture_uploads[i] = device->CreateBuffer(
            texture_upload_data[i].size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    if (draw.has_depth) {
        depth_upload = device->CreateBuffer(
            depth_data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    if (!use_gpu_checksum) {
        readback = device->CreateBuffer(
            draw.before.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    for (size_t slot = 1; slot < draw.targets.size(); ++slot) {
        extra_color_uploads[slot - 1] = device->CreateBuffer(
            draw.targets[slot].before.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        extra_readbacks[slot - 1] = device->CreateBuffer(
            draw.targets[slot].before.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    if (use_live_resources) {
        if (mapped_bindings.size() != 1 ||
            mapped_bindings[0].slot != 0) {
            result.error =
                "the live resource bundle supports one vertex binding at slot 0";
            cleanup();
            return result;
        }
    } else {
        for (size_t i = 0; i < mapped_bindings.size(); ++i) {
            vertex_buffers[i] = device->CreateBuffer(
                mapped_bindings[i].data.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
        }
    }
    if (draw.indexed) {
        index_buffer = device->CreateBuffer(
            draw.index_data.size(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    if (!draw.constant_buffers[0].empty()) {
        uniform0 = device->CreateBuffer(
            draw.constant_buffers[0].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    }
    if (!draw.constant_buffers[1].empty()) {
        uniform1 = device->CreateBuffer(
            draw.constant_buffers[1].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    }
    if (!draw.constant_buffers[2].empty()) {
        uniform2 = device->CreateBuffer(
            draw.constant_buffers[2].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &error, true);
    }
    if (!draw.constant_buffers[3].empty()) {
        uniform3 = device->CreateBuffer(
            draw.constant_buffers[3].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    for (size_t slot = 0; slot < 4; ++slot) {
        if (draw.ps_constant_buffers[slot].empty()) continue;
        uniform_ps[slot] = device->CreateBuffer(
            draw.ps_constant_buffers[slot].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    bool textures_ready = true;
    for (size_t i = 0; i < draw.textures.size(); ++i) {
        if (!texture_images[i].image || !texture_uploads[i].buffer) {
            textures_ready = false;
        }
    }
    bool vertex_buffers_ready = true;
    if (!use_live_resources) {
        for (size_t i = 0; i < mapped_bindings.size(); ++i) {
            if (!vertex_buffers[i].buffer) vertex_buffers_ready = false;
        }
    }
    bool extra_targets_ready = true;
    for (size_t slot = 1; slot < draw.targets.size(); ++slot) {
        if (!extra_color_images[slot - 1].image ||
            !extra_color_uploads[slot - 1].buffer ||
            !extra_readbacks[slot - 1].buffer) {
            extra_targets_ready = false;
        }
    }
    if (!color_image.image || !textures_ready || !vertex_buffers_ready ||
        !extra_targets_ready ||
        (draw.has_depth &&
         (!depth_image.image || !depth_upload.buffer || !depth_readback.buffer)) ||
        (draw.stencil_enable != 0 &&
         (!stencil_upload.buffer || !stencil_readback.buffer)) ||
        (!use_live_before && !color_upload.buffer) ||
        (!use_gpu_checksum && !readback.buffer) ||
        (draw.indexed && !index_buffer.buffer) ||
        (!draw.constant_buffers[0].empty() && !uniform0.buffer) ||
        (!draw.constant_buffers[1].empty() && !uniform1.buffer) ||
        (!draw.constant_buffers[2].empty() && !uniform2.buffer) ||
        (!draw.constant_buffers[3].empty() && !uniform3.buffer) ||
        (!draw.ps_constant_buffers[0].empty() && !uniform_ps[0].buffer) ||
        (!draw.ps_constant_buffers[1].empty() && !uniform_ps[1].buffer) ||
        (!draw.ps_constant_buffers[2].empty() && !uniform_ps[2].buffer) ||
        (!draw.ps_constant_buffers[3].empty() && !uniform_ps[3].buffer)) {
        result.error = error.empty() ? "Vulkan buffer/image creation failed" : error;
        cleanup();
        return result;
    }
    if (!use_live_before) {
        std::memcpy(color_upload.mapped, draw.before.data(), draw.before.size());
    }
    for (size_t slot = 1; slot < draw.targets.size(); ++slot) {
        std::memcpy(extra_color_uploads[slot - 1].mapped,
                    draw.targets[slot].before.data(),
                    draw.targets[slot].before.size());
    }
    for (size_t i = 0; i < draw.textures.size(); ++i) {
        std::memcpy(texture_uploads[i].mapped, texture_upload_data[i].data(),
                    texture_upload_data[i].size());
    }
    if (draw.has_depth) {
        std::memcpy(depth_upload.mapped, depth_data.data(), depth_data.size());
    }
    if (draw.stencil_enable != 0) {
        std::memcpy(stencil_upload.mapped, stencil_data.data(),
                    stencil_data.size());
    }
    for (size_t slot = 0; slot < 4; ++slot) {
        if (draw.ps_constant_buffers[slot].empty()) continue;
        std::memcpy(uniform_ps[slot].mapped,
                    draw.ps_constant_buffers[slot].data(),
                    draw.ps_constant_buffers[slot].size());
    }
    if (!use_live_resources) {
        for (size_t i = 0; i < mapped_bindings.size(); ++i) {
            std::memcpy(vertex_buffers[i].mapped,
                        mapped_bindings[i].data.data(),
                        mapped_bindings[i].data.size());
        }
        if (draw.indexed) {
            std::memcpy(index_buffer.mapped, draw.index_data.data(),
                        draw.index_data.size());
        }
        for (size_t cb = 0; cb < 4; ++cb) {
            if (draw.constant_buffers[cb].empty()) continue;
            vk::BufferAllocation* target = cb == 0   ? &uniform0
                                           : cb == 1 ? &uniform1
                                           : cb == 2 ? &uniform2
                                                     : &uniform3;
            std::memcpy(target->mapped, draw.constant_buffers[cb].data(),
                        draw.constant_buffers[cb].size());
        }
    }

    // One sampler per captured PS sampler slot; sN binds sampler slot N.
    std::array<int, 8> sampler_slot_index = {-1, -1, -1, -1, -1, -1, -1, -1};
    for (size_t s = 0; s < draw.samplers.size(); ++s) {
        const CapturedDrawSampler& captured = draw.samplers[s];
        sampler_slot_index[captured.slot] = static_cast<int>(s);
        VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        const uint32_t filter = captured.filter;
        const bool anisotropic = (filter & 0x40u) != 0;
        const uint32_t base_filter = filter & 0x3fu;
        const bool min_linear = base_filter == 16 || base_filter == 17 ||
                                base_filter == 20 || base_filter == 21 ||
                                anisotropic;
        const bool mag_linear = base_filter == 4 || base_filter == 5 ||
                                base_filter == 20 || base_filter == 21 ||
                                anisotropic;
        const bool mip_linear = base_filter == 1 || base_filter == 5 ||
                                base_filter == 17 || base_filter == 21 ||
                                anisotropic;
        sampler_info.magFilter = mag_linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sampler_info.minFilter = min_linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sampler_info.mipmapMode = mip_linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                            : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler_info.addressModeU = ToVkAddress(captured.address_u);
        sampler_info.addressModeV = ToVkAddress(captured.address_v);
        sampler_info.addressModeW = ToVkAddress(captured.address_w);
        sampler_info.minLod = (std::max)(0.0f, captured.min_lod);
        sampler_info.maxLod = (std::min)(16.0f, captured.max_lod);
        if (anisotropic) {
            if (!device->supports_sampler_anisotropy()) {
                result.error = "anisotropic samplers are not supported by this device";
                cleanup();
                return result;
            }
            sampler_info.anisotropyEnable = VK_TRUE;
            sampler_info.maxAnisotropy =
                (std::min)(16.0f, device->max_sampler_anisotropy());
        }
        if (fn.vkCreateSampler(handle, &sampler_info, nullptr,
                               &samplers[s]) != VK_SUCCESS) {
            result.error = "vkCreateSampler failed";
            cleanup();
            return result;
        }
    }

    if (use_gpu_checksum) {
        const std::vector<uint8_t> checksum_spirv(
            vultra::shaders::image_checksum.begin(),
            vultra::shaders::image_checksum.end());
        checksum_shader =
            device->CreateShaderModule(checksum_spirv.data(), checksum_spirv.size(), &error);
        checksum_source = device->CreateBuffer(
            draw.before.size(),
            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
        checksum_result = device->CreateBuffer(
            4 * sizeof(uint32_t),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
        if (need_checksum_readback) {
            checksum_readback = device->CreateBuffer(
                4 * sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
        }
        if (checksum_shader == VK_NULL_HANDLE || checksum_source.buffer == VK_NULL_HANDLE ||
            checksum_result.buffer == VK_NULL_HANDLE ||
            (need_checksum_readback &&
             (checksum_readback.buffer == VK_NULL_HANDLE ||
              checksum_readback.mapped == nullptr))) {
            result.error = error.empty() ? "GPU checksum resource creation failed" : error;
            cleanup();
            return result;
        }
        VkDescriptorSetLayoutBinding checksum_bindings[2] = {};
        for (uint32_t i = 0; i < 2; ++i) {
            checksum_bindings[i].binding = i;
            checksum_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            checksum_bindings[i].descriptorCount = 1;
            checksum_bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo checksum_layout_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        checksum_layout_info.bindingCount = 2;
        checksum_layout_info.pBindings = checksum_bindings;
        if (fn.vkCreateDescriptorSetLayout(handle, &checksum_layout_info, nullptr,
                                           &checksum_layout) != VK_SUCCESS) {
            result.error = "vkCreateDescriptorSetLayout (checksum) failed";
            cleanup();
            return result;
        }
        VkPipelineLayoutCreateInfo checksum_pipeline_info{
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        checksum_pipeline_info.setLayoutCount = 1;
        checksum_pipeline_info.pSetLayouts = &checksum_layout;
        if (fn.vkCreatePipelineLayout(handle, &checksum_pipeline_info, nullptr,
                                      &checksum_pipeline_layout) != VK_SUCCESS) {
            result.error = "vkCreatePipelineLayout (checksum) failed";
            cleanup();
            return result;
        }
        VkComputePipelineCreateInfo compute_info{
            VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        compute_info.stage.sType =
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        compute_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        compute_info.stage.module = checksum_shader;
        compute_info.stage.pName = "main";
        compute_info.layout = checksum_pipeline_layout;
        if (fn.vkCreateComputePipelines(handle, VK_NULL_HANDLE, 1, &compute_info, nullptr,
                                        &checksum_pipeline) != VK_SUCCESS) {
            result.error = "vkCreateComputePipelines (checksum) failed";
            cleanup();
            return result;
        }
        VkDescriptorPoolSize checksum_pool_size{};
        checksum_pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        checksum_pool_size.descriptorCount = 2;
        VkDescriptorPoolCreateInfo checksum_pool_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        checksum_pool_info.maxSets = 1;
        checksum_pool_info.poolSizeCount = 1;
        checksum_pool_info.pPoolSizes = &checksum_pool_size;
        if (fn.vkCreateDescriptorPool(handle, &checksum_pool_info, nullptr,
                                      &checksum_pool) != VK_SUCCESS) {
            result.error = "vkCreateDescriptorPool (checksum) failed";
            cleanup();
            return result;
        }
        VkDescriptorSetAllocateInfo checksum_alloc{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        checksum_alloc.descriptorPool = checksum_pool;
        checksum_alloc.descriptorSetCount = 1;
        checksum_alloc.pSetLayouts = &checksum_layout;
        if (fn.vkAllocateDescriptorSets(handle, &checksum_alloc, &checksum_set) !=
            VK_SUCCESS) {
            result.error = "vkAllocateDescriptorSets (checksum) failed";
            cleanup();
            return result;
        }
        VkDescriptorBufferInfo checksum_source_info{checksum_source.buffer, 0,
                                                    VK_WHOLE_SIZE};
        VkDescriptorBufferInfo checksum_result_info{checksum_result.buffer, 0,
                                                    4 * sizeof(uint32_t)};
        VkWriteDescriptorSet checksum_writes[2] = {};
        for (uint32_t i = 0; i < 2; ++i) {
            checksum_writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            checksum_writes[i].dstSet = checksum_set;
            checksum_writes[i].dstBinding = i;
            checksum_writes[i].descriptorCount = 1;
            checksum_writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        checksum_writes[0].pBufferInfo = &checksum_source_info;
        checksum_writes[1].pBufferInfo = &checksum_result_info;
        fn.vkUpdateDescriptorSets(handle, 2, checksum_writes, 0, nullptr);
    }

    if (use_flag) {
        const std::vector<uint8_t> flag_spirv(vultra::shaders::image_flag.begin(),
                                             vultra::shaders::image_flag.end());
        flag_shader =
            device->CreateShaderModule(flag_spirv.data(), flag_spirv.size(), &error);
        flag_result = device->CreateBuffer(
            sizeof(uint32_t),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
        if (flag_shader == VK_NULL_HANDLE || flag_result.buffer == VK_NULL_HANDLE) {
            result.error = error.empty() ? "GPU flag resource creation failed" : error;
            cleanup();
            return result;
        }
        VkDescriptorSetLayoutBinding flag_bindings[2] = {};
        for (uint32_t i = 0; i < 2; ++i) {
            flag_bindings[i].binding = i;
            flag_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            flag_bindings[i].descriptorCount = 1;
            flag_bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo flag_layout_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        flag_layout_info.bindingCount = 2;
        flag_layout_info.pBindings = flag_bindings;
        if (fn.vkCreateDescriptorSetLayout(handle, &flag_layout_info, nullptr,
                                           &flag_layout) != VK_SUCCESS) {
            result.error = "vkCreateDescriptorSetLayout (flag) failed";
            cleanup();
            return result;
        }
        VkPushConstantRange flag_range{};
        flag_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        flag_range.size = 4 * sizeof(uint32_t);
        VkPipelineLayoutCreateInfo flag_pipeline_layout_info{
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        flag_pipeline_layout_info.setLayoutCount = 1;
        flag_pipeline_layout_info.pSetLayouts = &flag_layout;
        flag_pipeline_layout_info.pushConstantRangeCount = 1;
        flag_pipeline_layout_info.pPushConstantRanges = &flag_range;
        if (fn.vkCreatePipelineLayout(handle, &flag_pipeline_layout_info, nullptr,
                                      &flag_pipeline_layout) != VK_SUCCESS) {
            result.error = "vkCreatePipelineLayout (flag) failed";
            cleanup();
            return result;
        }
        VkComputePipelineCreateInfo flag_pipeline_info{
            VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        flag_pipeline_info.stage.sType =
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        flag_pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        flag_pipeline_info.stage.module = flag_shader;
        flag_pipeline_info.stage.pName = "main";
        flag_pipeline_info.layout = flag_pipeline_layout;
        if (fn.vkCreateComputePipelines(handle, VK_NULL_HANDLE, 1, &flag_pipeline_info,
                                        nullptr, &flag_pipeline) != VK_SUCCESS) {
            result.error = "vkCreateComputePipelines (flag) failed";
            cleanup();
            return result;
        }
        VkDescriptorPoolSize flag_pool_size{};
        flag_pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        flag_pool_size.descriptorCount = 2;
        VkDescriptorPoolCreateInfo flag_pool_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        flag_pool_info.maxSets = 1;
        flag_pool_info.poolSizeCount = 1;
        flag_pool_info.pPoolSizes = &flag_pool_size;
        if (fn.vkCreateDescriptorPool(handle, &flag_pool_info, nullptr, &flag_pool) !=
            VK_SUCCESS) {
            result.error = "vkCreateDescriptorPool (flag) failed";
            cleanup();
            return result;
        }
        VkDescriptorSetAllocateInfo flag_alloc{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        flag_alloc.descriptorPool = flag_pool;
        flag_alloc.descriptorSetCount = 1;
        flag_alloc.pSetLayouts = &flag_layout;
        if (fn.vkAllocateDescriptorSets(handle, &flag_alloc, &flag_set) != VK_SUCCESS) {
            result.error = "vkAllocateDescriptorSets (flag) failed";
            cleanup();
            return result;
        }
        VkDescriptorBufferInfo flag_sums_info{checksum_result.buffer, 0,
                                              4 * sizeof(uint32_t)};
        VkDescriptorBufferInfo flag_result_info{flag_result.buffer, 0, sizeof(uint32_t)};
        VkWriteDescriptorSet flag_writes[2] = {};
        for (uint32_t i = 0; i < 2; ++i) {
            flag_writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            flag_writes[i].dstSet = flag_set;
            flag_writes[i].dstBinding = i;
            flag_writes[i].descriptorCount = 1;
            flag_writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        flag_writes[0].pBufferInfo = &flag_sums_info;
        flag_writes[1].pBufferInfo = &flag_result_info;
        fn.vkUpdateDescriptorSets(handle, 2, flag_writes, 0, nullptr);
    }

    if (shared_texture != nullptr) {
        if (!shared_keyed_mutex ||
            !selected->SupportsExtension(VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME)) {
            result.error = "the shared-texture path requires VK_KHR_win32_keyed_mutex";
            cleanup();
            return result;
        }
        if (shared_width != draw.width || shared_height != draw.height) {
            result.error = "the shared texture extent does not match the captured draw";
            cleanup();
            return result;
        }
        if (rt_format != VK_FORMAT_R8G8B8A8_UNORM &&
            rt_format != VK_FORMAT_R8G8B8A8_SRGB) {
            result.error =
                "the shared-texture path currently supports R8G8B8A8 UNORM/SRGB only";
            cleanup();
            return result;
        }

        VkPhysicalDeviceExternalImageFormatInfo external_format{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        external_format.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkPhysicalDeviceImageFormatInfo2 format_info{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
        format_info.format = rt_format;
        format_info.type = VK_IMAGE_TYPE_2D;
        format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        format_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                            VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        format_info.pNext = &external_format;
        VkExternalImageFormatProperties external_properties{
            VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 image_properties{
            VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
        image_properties.pNext = &external_properties;
        const VkResult format_result =
            instance->loader().functions().vkGetPhysicalDeviceImageFormatProperties2(
                selected->physical_device, &format_info, &image_properties);
        if (format_result != VK_SUCCESS ||
            (external_properties.externalMemoryProperties.externalMemoryFeatures &
             VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
            result.error = "the D3D11 shared texture is not importable";
            cleanup();
            return result;
        }

        VkExternalMemoryImageCreateInfo external_image{
            VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        external_image.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image_info.pNext = &external_image;
        image_info.imageType = VK_IMAGE_TYPE_2D;
        image_info.format = rt_format;
        image_info.extent = {draw.width, draw.height, 1};
        image_info.mipLevels = 1;
        image_info.arrayLayers = 1;
        image_info.samples = VK_SAMPLE_COUNT_1_BIT;
        image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        image_info.usage = format_info.usage;
        image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (fn.vkCreateImage(handle, &image_info, nullptr, &shared_image) != VK_SUCCESS) {
            result.error = "vkCreateImage failed for the D3D11 shared texture";
            cleanup();
            return result;
        }
        VkMemoryRequirements requirements{};
        fn.vkGetImageMemoryRequirements(handle, shared_image, &requirements);
        const auto get_handle_properties =
            reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
                fn.vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR"));
        if (get_handle_properties == nullptr) {
            result.error = "vkGetMemoryWin32HandlePropertiesKHR is not available";
            cleanup();
            return result;
        }
        VkMemoryWin32HandlePropertiesKHR handle_properties{
            VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        const VkResult handle_result = get_handle_properties(
            handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, shared_texture,
            &handle_properties);
        if (handle_result != VK_SUCCESS) {
            result.error = "vkGetMemoryWin32HandlePropertiesKHR failed (VkResult " +
                           std::to_string(static_cast<int>(handle_result)) + ")";
            cleanup();
            return result;
        }
        const uint32_t compatible_types =
            requirements.memoryTypeBits & handle_properties.memoryTypeBits;
        uint32_t memory_type =
            device->FindMemoryType(compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memory_type == UINT32_MAX) {
            memory_type = device->FindMemoryType(compatible_types, 0);
        }
        if (memory_type == UINT32_MAX) {
            result.error = "no compatible Vulkan memory type for the shared texture";
            cleanup();
            return result;
        }
        VkMemoryDedicatedAllocateInfo dedicated{
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image = shared_image;
        VkImportMemoryWin32HandleInfoKHR import{
            VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        import.handle = shared_texture;
        import.pNext = &dedicated;
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = memory_type;
        allocate.pNext = &import;
        if (fn.vkAllocateMemory(handle, &allocate, nullptr, &shared_memory) != VK_SUCCESS) {
            result.error = "vkAllocateMemory failed for the shared texture";
            cleanup();
            return result;
        }
        if (fn.vkBindImageMemory(handle, shared_image, shared_memory, 0) != VK_SUCCESS) {
            result.error = "vkBindImageMemory failed for the shared texture";
            cleanup();
            return result;
        }
        result.shared_texture_ok = true;
    }

    if (use_flag) {
        if (!shared_keyed_mutex ||
            !selected->SupportsExtension(VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME)) {
            result.error = "the flag path requires VK_KHR_win32_keyed_mutex";
            cleanup();
            return result;
        }
        const VkFormat flag_format = VK_FORMAT_R8_UINT;
        VkPhysicalDeviceExternalImageFormatInfo flag_external_format{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        flag_external_format.handleType =
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkPhysicalDeviceImageFormatInfo2 flag_format_info{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
        flag_format_info.format = flag_format;
        flag_format_info.type = VK_IMAGE_TYPE_2D;
        flag_format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        flag_format_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                 VK_IMAGE_USAGE_SAMPLED_BIT;
        flag_format_info.pNext = &flag_external_format;
        VkExternalImageFormatProperties flag_external_properties{
            VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 flag_properties{
            VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
        flag_properties.pNext = &flag_external_properties;
        const VkResult flag_format_result =
            instance->loader().functions().vkGetPhysicalDeviceImageFormatProperties2(
                selected->physical_device, &flag_format_info, &flag_properties);
        if (flag_format_result != VK_SUCCESS ||
            (flag_external_properties.externalMemoryProperties.externalMemoryFeatures &
             VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
            result.error = "the D3D11 flag texture is not importable";
            cleanup();
            return result;
        }
        VkExternalMemoryImageCreateInfo flag_external_image{
            VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        flag_external_image.handleTypes =
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkImageCreateInfo flag_image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        flag_image_info.pNext = &flag_external_image;
        flag_image_info.imageType = VK_IMAGE_TYPE_2D;
        flag_image_info.format = flag_format;
        flag_image_info.extent = {1, 1, 1};
        flag_image_info.mipLevels = 1;
        flag_image_info.arrayLayers = 1;
        flag_image_info.samples = VK_SAMPLE_COUNT_1_BIT;
        flag_image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        flag_image_info.usage = flag_format_info.usage;
        flag_image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        flag_image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (fn.vkCreateImage(handle, &flag_image_info, nullptr, &flag_image) !=
            VK_SUCCESS) {
            result.error = "vkCreateImage failed for the D3D11 flag texture";
            cleanup();
            return result;
        }
        VkMemoryRequirements flag_requirements{};
        fn.vkGetImageMemoryRequirements(handle, flag_image, &flag_requirements);
        const auto get_flag_handle_properties =
            reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
                fn.vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR"));
        if (get_flag_handle_properties == nullptr) {
            result.error = "vkGetMemoryWin32HandlePropertiesKHR is not available";
            cleanup();
            return result;
        }
        VkMemoryWin32HandlePropertiesKHR flag_handle_properties{
            VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        const VkResult flag_handle_result = get_flag_handle_properties(
            handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, flag_texture,
            &flag_handle_properties);
        if (flag_handle_result != VK_SUCCESS) {
            result.error =
                "vkGetMemoryWin32HandlePropertiesKHR failed for the flag texture (VkResult " +
                std::to_string(static_cast<int>(flag_handle_result)) + ")";
            cleanup();
            return result;
        }
        const uint32_t flag_compatible_types =
            flag_requirements.memoryTypeBits & flag_handle_properties.memoryTypeBits;
        uint32_t flag_memory_type = device->FindMemoryType(
            flag_compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (flag_memory_type == UINT32_MAX) {
            flag_memory_type = device->FindMemoryType(flag_compatible_types, 0);
        }
        if (flag_memory_type == UINT32_MAX) {
            result.error = "no compatible Vulkan memory type for the flag texture";
            cleanup();
            return result;
        }
        VkMemoryDedicatedAllocateInfo flag_dedicated{
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        flag_dedicated.image = flag_image;
        VkImportMemoryWin32HandleInfoKHR flag_import{
            VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        flag_import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        flag_import.handle = flag_texture;
        flag_import.pNext = &flag_dedicated;
        VkMemoryAllocateInfo flag_allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        flag_allocate.allocationSize = flag_requirements.size;
        flag_allocate.memoryTypeIndex = flag_memory_type;
        flag_allocate.pNext = &flag_import;
        if (fn.vkAllocateMemory(handle, &flag_allocate, nullptr, &flag_memory) !=
            VK_SUCCESS) {
            result.error = "vkAllocateMemory failed for the flag texture";
            cleanup();
            return result;
        }
        if (fn.vkBindImageMemory(handle, flag_image, flag_memory, 0) != VK_SUCCESS) {
            result.error = "vkBindImageMemory failed for the flag texture";
            cleanup();
            return result;
        }
        result.flag_texture_ok = true;
    }

    if (use_live_before) {
        const VkFormat before_format = rt_format;
        VkPhysicalDeviceExternalImageFormatInfo before_external_format{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        before_external_format.handleType =
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkPhysicalDeviceImageFormatInfo2 before_format_info{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
        before_format_info.format = before_format;
        before_format_info.type = VK_IMAGE_TYPE_2D;
        before_format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        before_format_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        before_format_info.pNext = &before_external_format;
        VkExternalImageFormatProperties before_external_properties{
            VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 before_properties{
            VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
        before_properties.pNext = &before_external_properties;
        const VkResult before_format_result =
            instance->loader().functions().vkGetPhysicalDeviceImageFormatProperties2(
                selected->physical_device, &before_format_info, &before_properties);
        if (before_format_result != VK_SUCCESS ||
            (before_external_properties.externalMemoryProperties.externalMemoryFeatures &
             VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
            result.error = "the D3D11 before texture is not importable";
            cleanup();
            return result;
        }
        VkExternalMemoryImageCreateInfo before_external_image{
            VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        before_external_image.handleTypes =
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkImageCreateInfo before_image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        before_image_info.pNext = &before_external_image;
        before_image_info.imageType = VK_IMAGE_TYPE_2D;
        before_image_info.format = before_format;
        before_image_info.extent = {draw.width, draw.height, 1};
        before_image_info.mipLevels = 1;
        before_image_info.arrayLayers = 1;
        before_image_info.samples = VK_SAMPLE_COUNT_1_BIT;
        before_image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        before_image_info.usage = before_format_info.usage;
        before_image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        before_image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (fn.vkCreateImage(handle, &before_image_info, nullptr, &before_image) !=
            VK_SUCCESS) {
            result.error = "vkCreateImage failed for the D3D11 before texture";
            cleanup();
            return result;
        }
        VkMemoryRequirements before_requirements{};
        fn.vkGetImageMemoryRequirements(handle, before_image, &before_requirements);
        const auto get_before_handle_properties =
            reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
                fn.vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR"));
        if (get_before_handle_properties == nullptr) {
            result.error = "vkGetMemoryWin32HandlePropertiesKHR is not available";
            cleanup();
            return result;
        }
        VkMemoryWin32HandlePropertiesKHR before_handle_properties{
            VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        const VkResult before_handle_result = get_before_handle_properties(
            handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, before_texture,
            &before_handle_properties);
        if (before_handle_result != VK_SUCCESS) {
            result.error =
                "vkGetMemoryWin32HandlePropertiesKHR failed for the before texture (VkResult " +
                std::to_string(static_cast<int>(before_handle_result)) + ")";
            cleanup();
            return result;
        }
        const uint32_t before_compatible_types =
            before_requirements.memoryTypeBits & before_handle_properties.memoryTypeBits;
        uint32_t before_memory_type = device->FindMemoryType(
            before_compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (before_memory_type == UINT32_MAX) {
            before_memory_type = device->FindMemoryType(before_compatible_types, 0);
        }
        if (before_memory_type == UINT32_MAX) {
            result.error = "no compatible Vulkan memory type for the before texture";
            cleanup();
            return result;
        }
        VkMemoryDedicatedAllocateInfo before_dedicated{
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        before_dedicated.image = before_image;
        VkImportMemoryWin32HandleInfoKHR before_import{
            VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        before_import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        before_import.handle = before_texture;
        before_import.pNext = &before_dedicated;
        VkMemoryAllocateInfo before_allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        before_allocate.allocationSize = before_requirements.size;
        before_allocate.memoryTypeIndex = before_memory_type;
        before_allocate.pNext = &before_import;
        if (fn.vkAllocateMemory(handle, &before_allocate, nullptr, &before_memory) !=
            VK_SUCCESS) {
            result.error = "vkAllocateMemory failed for the before texture";
            cleanup();
            return result;
        }
        if (fn.vkBindImageMemory(handle, before_image, before_memory, 0) != VK_SUCCESS) {
            result.error = "vkBindImageMemory failed for the before texture";
            cleanup();
            return result;
        }
    }

    if (use_live_resources) {
        const VkFormat bundle_format = VK_FORMAT_R8_UINT;
        VkPhysicalDeviceExternalImageFormatInfo external_format{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        external_format.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkPhysicalDeviceImageFormatInfo2 format_info{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
        format_info.format = bundle_format;
        format_info.type = VK_IMAGE_TYPE_2D;
        format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        format_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        format_info.pNext = &external_format;
        VkExternalImageFormatProperties external_properties{
            VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 properties{
            VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
        properties.pNext = &external_properties;
        const VkResult format_result =
            instance->loader().functions().vkGetPhysicalDeviceImageFormatProperties2(
                selected->physical_device, &format_info, &properties);
        if (format_result != VK_SUCCESS ||
            (external_properties.externalMemoryProperties.externalMemoryFeatures &
             VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
            result.error = "the D3D11 live resource bundle is not importable";
            cleanup();
            return result;
        }
        VkExternalMemoryImageCreateInfo external_image{
            VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        external_image.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image_info.pNext = &external_image;
        image_info.imageType = VK_IMAGE_TYPE_2D;
        image_info.format = bundle_format;
        image_info.extent = {bundle_width, bundle_height, 1};
        image_info.mipLevels = 1;
        image_info.arrayLayers = 1;
        image_info.samples = VK_SAMPLE_COUNT_1_BIT;
        image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        image_info.usage = format_info.usage;
        image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (fn.vkCreateImage(handle, &image_info, nullptr, &bundle_image) !=
            VK_SUCCESS) {
            result.error = "vkCreateImage failed for the live resource bundle";
            cleanup();
            return result;
        }
        VkMemoryRequirements requirements{};
        fn.vkGetImageMemoryRequirements(handle, bundle_image, &requirements);
        const auto get_handle_properties =
            reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
                fn.vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR"));
        if (get_handle_properties == nullptr) {
            result.error = "vkGetMemoryWin32HandlePropertiesKHR is not available";
            cleanup();
            return result;
        }
        VkMemoryWin32HandlePropertiesKHR handle_properties{
            VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
        const VkResult handle_result = get_handle_properties(
            handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, bundle_texture,
            &handle_properties);
        if (handle_result != VK_SUCCESS) {
            result.error =
                "vkGetMemoryWin32HandlePropertiesKHR failed for the bundle (VkResult " +
                std::to_string(static_cast<int>(handle_result)) + ")";
            cleanup();
            return result;
        }
        const uint32_t compatible_types =
            requirements.memoryTypeBits & handle_properties.memoryTypeBits;
        uint32_t memory_type = device->FindMemoryType(
            compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memory_type == UINT32_MAX) {
            memory_type = device->FindMemoryType(compatible_types, 0);
        }
        if (memory_type == UINT32_MAX) {
            result.error = "no compatible Vulkan memory type for the bundle";
            cleanup();
            return result;
        }
        VkMemoryDedicatedAllocateInfo dedicated{
            VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image = bundle_image;
        VkImportMemoryWin32HandleInfoKHR import{
            VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        import.handle = bundle_texture;
        import.pNext = &dedicated;
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = memory_type;
        allocate.pNext = &import;
        if (fn.vkAllocateMemory(handle, &allocate, nullptr, &bundle_image_memory) !=
            VK_SUCCESS) {
            result.error = "vkAllocateMemory failed for the live resource bundle";
            cleanup();
            return result;
        }
        if (fn.vkBindImageMemory(handle, bundle_image, bundle_image_memory, 0) !=
            VK_SUCCESS) {
            result.error = "vkBindImageMemory failed for the live resource bundle";
            cleanup();
            return result;
        }
        live_bundle = device->CreateBuffer(
            live_offsets->bundle_size,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
        if (live_bundle.buffer == VK_NULL_HANDLE) {
            result.error = error.empty() ? "live bundle buffer creation failed" : error;
            cleanup();
            return result;
        }
    }

    const uint32_t vs_ubo_count = external_backend_shaders ? 4 : 3;
    VkDescriptorSetLayoutBinding ubo_bindings[4] = {};
    for (uint32_t i = 0; i < vs_ubo_count; ++i) {
        ubo_bindings[i].binding = i;
        ubo_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        ubo_bindings[i].descriptorCount = 1;
        ubo_bindings[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    }
    VkDescriptorSetLayoutCreateInfo ubo_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ubo_layout_info.bindingCount = vs_ubo_count;
    ubo_layout_info.pBindings = ubo_bindings;
    if (fn.vkCreateDescriptorSetLayout(handle, &ubo_layout_info, nullptr, &ubo_layout) !=
        VK_SUCCESS) {
        result.error = "vkCreateDescriptorSetLayout (UBO) failed";
        cleanup();
        return result;
    }
    VkDescriptorSetLayoutBinding ps_bindings[28]{};
    uint32_t ps_binding_count = 1;
    if (external_backend_shaders) {
        // Set 1 is the external pixel-stage set: uniform buffers 0-3,
        // samplers 4-11, sampled images 12-19 and combined image samplers
        // 20-27 for t0-t7. The SPIR-V is rewritten to these bindings before
        // module creation.
        for (uint32_t i = 0; i < 4; ++i) {
            ps_bindings[i].binding = i;
            ps_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            ps_bindings[i].descriptorCount = 1;
            ps_bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        for (uint32_t i = 0; i < 8; ++i) {
            ps_bindings[4 + i].binding = 4 + i;
            ps_bindings[4 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            ps_bindings[4 + i].descriptorCount = 1;
            ps_bindings[4 + i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        for (uint32_t i = 0; i < 8; ++i) {
            ps_bindings[12 + i].binding = 12 + i;
            ps_bindings[12 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            ps_bindings[12 + i].descriptorCount = 1;
            ps_bindings[12 + i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        for (uint32_t i = 0; i < 8; ++i) {
            ps_bindings[20 + i].binding = 20 + i;
            ps_bindings[20 + i].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            ps_bindings[20 + i].descriptorCount = 1;
            ps_bindings[20 + i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        ps_binding_count = 28;
    } else {
        ps_bindings[0].binding = 0;
        ps_bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        ps_bindings[0].descriptorCount = 1;
        ps_bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo texture_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    texture_layout_info.bindingCount = ps_binding_count;
    texture_layout_info.pBindings = ps_bindings;
    if (fn.vkCreateDescriptorSetLayout(handle, &texture_layout_info, nullptr, &texture_layout) !=
        VK_SUCCESS) {
        result.error = "vkCreateDescriptorSetLayout (texture) failed";
        cleanup();
        return result;
    }
    const VkDescriptorSetLayout set_layouts[2] = {ubo_layout, texture_layout};
    VkPipelineLayoutCreateInfo pipeline_layout_info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 2;
    pipeline_layout_info.pSetLayouts = set_layouts;
    if (fn.vkCreatePipelineLayout(handle, &pipeline_layout_info, nullptr, &pipeline_layout) !=
        VK_SUCCESS) {
        result.error = "vkCreatePipelineLayout failed";
        cleanup();
        return result;
    }

    VkDescriptorPoolSize pool_sizes[4] = {};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    pool_sizes[0].descriptorCount = external_backend_shaders ? 8 : 3;
    uint32_t pool_size_count = 2;
    if (external_backend_shaders) {
        pool_sizes[1].type = VK_DESCRIPTOR_TYPE_SAMPLER;
        pool_sizes[1].descriptorCount = 8;
        pool_sizes[2].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        pool_sizes[2].descriptorCount = 8;
        pool_sizes[3].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        pool_sizes[3].descriptorCount = 8;
        pool_size_count = 4;
    } else {
        pool_sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        pool_sizes[1].descriptorCount = 1;
    }
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 2;
    pool_info.poolSizeCount = pool_size_count;
    pool_info.pPoolSizes = pool_sizes;
    if (fn.vkCreateDescriptorPool(handle, &pool_info, nullptr, &pool) != VK_SUCCESS) {
        result.error = "vkCreateDescriptorPool failed";
        cleanup();
        return result;
    }
    VkDescriptorSetAllocateInfo alloc_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc_info.descriptorPool = pool;
    alloc_info.descriptorSetCount = 2;
    alloc_info.pSetLayouts = set_layouts;
    VkDescriptorSet sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    if (fn.vkAllocateDescriptorSets(handle, &alloc_info, sets) != VK_SUCCESS) {
        result.error = "vkAllocateDescriptorSets failed";
        cleanup();
        return result;
    }
    const VkBuffer ubo_buffers[4] = {
        use_live_resources ? live_bundle.buffer : uniform0.buffer,
        use_live_resources ? live_bundle.buffer : uniform1.buffer,
        use_live_resources ? live_bundle.buffer : uniform2.buffer,
        uniform3.buffer,
    };
    const VkDeviceSize ubo_offsets[4] = {
        use_live_resources ? live_offsets->cb0_offset : 0,
        use_live_resources ? live_offsets->cb1_offset : 0,
        use_live_resources ? live_offsets->cb2_offset : 0,
        0,
    };
    const uint32_t live_cb_sizes[3] = {
        live_offsets != nullptr ? live_offsets->cb0_size : 0,
        live_offsets != nullptr ? live_offsets->cb1_size : 0,
        live_offsets != nullptr ? live_offsets->cb2_size : 0,
    };
    VkDescriptorBufferInfo buffer_infos[4] = {};
    VkWriteDescriptorSet writes[32] = {};
    uint32_t write_count = 0;
    for (uint32_t i = 0; i < vs_ubo_count; ++i) {
        if (draw.constant_buffers[i].empty()) continue;
        const uint32_t buffer_size =
            i == 3
                ? static_cast<uint32_t>(draw.constant_buffers[3].size())
                : (use_live_resources
                       ? (std::min)(live_cb_sizes[i],
                                    static_cast<uint32_t>(draw.constant_buffers[i].size()))
                       : static_cast<uint32_t>(draw.constant_buffers[i].size()));
        buffer_infos[write_count] = {ubo_buffers[i], ubo_offsets[i], buffer_size};
        writes[write_count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[write_count].dstSet = sets[0];
        writes[write_count].dstBinding = i;
        writes[write_count].descriptorCount = 1;
        writes[write_count].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[write_count].pBufferInfo = &buffer_infos[write_count];
        ++write_count;
    }
    std::array<VkDescriptorBufferInfo, 4> ps_cb_infos{};
    std::array<VkDescriptorImageInfo, 8> sampler_infos{};
    std::array<VkDescriptorImageInfo, 8> image_infos{};
    std::array<VkDescriptorImageInfo, 8> combined_infos{};
    if (external_backend_shaders) {
        for (uint32_t reg = 0; reg < 4; ++reg) {
            if (draw.ps_constant_buffers[reg].empty()) continue;
            ps_cb_infos[reg] = {
                uniform_ps[reg].buffer, 0,
                static_cast<VkDeviceSize>(draw.ps_constant_buffers[reg].size())};
            writes[write_count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[write_count].dstSet = sets[1];
            writes[write_count].dstBinding = reg;
            writes[write_count].descriptorCount = 1;
            writes[write_count].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            writes[write_count].pBufferInfo = &ps_cb_infos[reg];
            ++write_count;
        }
        for (uint32_t reg = 0; reg < 8; ++reg) {
            if ((ps_resource_counts.sampler_mask & (1u << reg)) == 0) continue;
            int index = sampler_slot_index[reg];
            if (index < 0 && draw.legacy_sampler_slot0) index = 0;
            if (index < 0) {
                result.error =
                    "the external PS uses sampler s" + std::to_string(reg) +
                    " which the capture does not provide";
                cleanup();
                return result;
            }
            sampler_infos[reg].sampler = samplers[index];
            writes[write_count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[write_count].dstSet = sets[1];
            writes[write_count].dstBinding = 4 + reg;
            writes[write_count].descriptorCount = 1;
            writes[write_count].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            writes[write_count].pImageInfo = &sampler_infos[reg];
            ++write_count;
        }
        for (uint32_t reg = 0; reg < 8; ++reg) {
            if ((ps_resource_counts.image_mask & (1u << reg)) == 0) continue;
            if (reg >= draw.textures.size()) {
                result.error =
                    "the external PS samples a texture slot the capture lacks";
                cleanup();
                return result;
            }
            image_infos[reg].imageView = texture_images[reg].view;
            image_infos[reg].imageLayout =
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            writes[write_count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[write_count].dstSet = sets[1];
            writes[write_count].dstBinding = 12 + reg;
            writes[write_count].descriptorCount = 1;
            writes[write_count].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            writes[write_count].pImageInfo = &image_infos[reg];
            ++write_count;
        }
        for (uint32_t reg = 0; reg < 8; ++reg) {
            if ((ps_resource_counts.combined_mask & (1u << reg)) == 0) continue;
            if (reg >= draw.textures.size()) {
                result.error =
                    "the external PS samples a texture slot the capture lacks";
                cleanup();
                return result;
            }
            int sampler_index = sampler_slot_index[reg];
            if (sampler_index < 0 && draw.legacy_sampler_slot0) sampler_index = 0;
            if (sampler_index < 0) {
                result.error = "the external PS uses a sampler the capture lacks";
                cleanup();
                return result;
            }
            combined_infos[reg].sampler = samplers[sampler_index];
            combined_infos[reg].imageView = texture_images[reg].view;
            combined_infos[reg].imageLayout =
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            writes[write_count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[write_count].dstSet = sets[1];
            writes[write_count].dstBinding = 20 + reg;
            writes[write_count].descriptorCount = 1;
            writes[write_count].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[write_count].pImageInfo = &combined_infos[reg];
            ++write_count;
        }
    } else {
        image_infos[0].sampler = samplers[0];
        image_infos[0].imageView = texture_images[0].view;
        image_infos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        writes[write_count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[write_count].dstSet = sets[1];
        writes[write_count].dstBinding = 0;
        writes[write_count].descriptorCount = 1;
        writes[write_count].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[write_count].pImageInfo = &image_infos[0];
        ++write_count;
    }
    fn.vkUpdateDescriptorSets(handle, write_count, writes, 0, nullptr);

    const uint32_t target_count = static_cast<uint32_t>(draw.targets.size());
    VkAttachmentDescription attachments[5] = {};
    for (uint32_t slot = 0; slot < target_count; ++slot) {
        attachments[slot].format = rt_format;
        attachments[slot].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[slot].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        attachments[slot].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[slot].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[slot].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[slot].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments[slot].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    uint32_t attachment_count = target_count;
    std::array<VkAttachmentReference, 4> color_references{};
    for (uint32_t slot = 0; slot < target_count; ++slot) {
        color_references[slot] = {slot, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    }
    VkAttachmentReference depth_reference{
        target_count, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = target_count;
    subpass.pColorAttachments = color_references.data();
    if (draw.has_depth) {
        attachments[target_count].format = VK_FORMAT_D32_SFLOAT_S8_UINT;
        attachments[target_count].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[target_count].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        attachments[target_count].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[target_count].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[target_count].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[target_count].initialLayout =
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        attachments[target_count].finalLayout =
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        attachment_count = target_count + 1;
        subpass.pDepthStencilAttachment = &depth_reference;
    }
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    if (draw.has_depth) {
        dependency.srcStageMask |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        dependency.dstStageMask |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        if (draw.depth_write != 0) {
            dependency.srcStageMask |= VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            dependency.dstStageMask |= VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        }
        dependency.dstAccessMask |=
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = attachment_count;
    render_pass_info.pAttachments = attachments;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    if (fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass) != VK_SUCCESS) {
        result.error = "vkCreateRenderPass failed";
        cleanup();
        return result;
    }
    std::array<VkImageView, 5> framebuffer_views{};
    framebuffer_views[0] = color_image.view;
    for (uint32_t slot = 1; slot < target_count; ++slot) {
        framebuffer_views[slot] = extra_color_images[slot - 1].view;
    }
    if (draw.has_depth) framebuffer_views[target_count] = depth_image.view;
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = attachment_count;
    framebuffer_info.pAttachments = framebuffer_views.data();
    framebuffer_info.width = draw.width;
    framebuffer_info.height = draw.height;
    framebuffer_info.layers = 1;
    if (fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer) != VK_SUCCESS) {
        result.error = "vkCreateFramebuffer failed";
        cleanup();
        return result;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    std::array<VkVertexInputBindingDescription, 16> vertex_bindings{};
    for (size_t i = 0; i < mapped_bindings.size() && i < vertex_bindings.size();
         ++i) {
        vertex_bindings[i] = {
            mapped_bindings[i].slot, mapped_bindings[i].stride,
            mapped_bindings[i].step_rate == 2
                ? VK_VERTEX_INPUT_RATE_INSTANCE
                : VK_VERTEX_INPUT_RATE_VERTEX};
    }
    std::array<VkVertexInputAttributeDescription, 16> vertex_attributes{};
    for (size_t i = 0; i < mapped_attributes.size() && i < vertex_attributes.size(); ++i) {
        VkFormat format = VK_FORMAT_UNDEFINED;
        if (!ToVkVertexFormat(mapped_attributes[i].format, mapped_attributes[i].location, &format)) {
            result.error = "captured vertex format is not supported";
            cleanup();
            return result;
        }
        vertex_attributes[i] = {mapped_attributes[i].location,
                                mapped_attributes[i].binding, format,
                                mapped_attributes[i].offset};
    }
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex_input.vertexBindingDescriptionCount = static_cast<uint32_t>(
        (std::min)(mapped_bindings.size(), vertex_bindings.size()));
    vertex_input.pVertexBindingDescriptions = vertex_bindings.data();
    vertex_input.vertexAttributeDescriptionCount = static_cast<uint32_t>(
        (std::min)(mapped_attributes.size(), vertex_attributes.size()));
    vertex_input.pVertexAttributeDescriptions = vertex_attributes.data();
    VkPipelineInputAssemblyStateCreateInfo input_assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    input_assembly.topology = draw.topology == 5
                                  ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
                                  : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport_state{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rasterizer{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.cullMode = draw.cull_mode == 2   ? VK_CULL_MODE_FRONT_BIT
                          : draw.cull_mode == 3 ? VK_CULL_MODE_BACK_BIT
                                                : VK_CULL_MODE_NONE;
    // The replay viewport is y-flipped, so D3D's front winding appears
    // reversed in Vulkan: invert the captured FrontCounterClockwise.
    rasterizer.frontFace = draw.front_ccw
                               ? VK_FRONT_FACE_CLOCKWISE
                               : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth_stencil{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_stencil.depthTestEnable = draw.has_depth ? VK_TRUE : VK_FALSE;
    depth_stencil.depthWriteEnable =
        (draw.has_depth && draw.depth_write != 0) ? VK_TRUE : VK_FALSE;
    depth_stencil.depthCompareOp =
        draw.has_depth ? ToVkCompareOp(draw.depth_func) : VK_COMPARE_OP_ALWAYS;
    depth_stencil.depthBoundsTestEnable = VK_FALSE;
    depth_stencil.stencilTestEnable = draw.stencil_enable != 0 ? VK_TRUE : VK_FALSE;
    if (draw.stencil_enable != 0) {
        depth_stencil.front.failOp = ToVkStencilOp(draw.front_fail);
        depth_stencil.front.passOp = ToVkStencilOp(draw.front_pass);
        depth_stencil.front.depthFailOp = ToVkStencilOp(draw.front_zfail);
        depth_stencil.front.compareOp = ToVkCompareOp(draw.front_func);
        depth_stencil.front.compareMask = draw.stencil_read_mask;
        depth_stencil.front.writeMask = draw.stencil_write_mask;
        depth_stencil.front.reference = draw.stencil_ref;
        depth_stencil.back.failOp = ToVkStencilOp(draw.back_fail);
        depth_stencil.back.passOp = ToVkStencilOp(draw.back_pass);
        depth_stencil.back.depthFailOp = ToVkStencilOp(draw.back_zfail);
        depth_stencil.back.compareOp = ToVkCompareOp(draw.back_func);
        depth_stencil.back.compareMask = draw.stencil_read_mask;
        depth_stencil.back.writeMask = draw.stencil_write_mask;
        depth_stencil.back.reference = draw.stencil_ref;
    }
    std::array<VkPipelineColorBlendAttachmentState, 4> blend_attachments{};
    for (uint32_t slot = 0; slot < target_count; ++slot) {
        const CapturedDrawTarget& target = draw.targets[slot];
        VkPipelineColorBlendAttachmentState& blend = blend_attachments[slot];
        blend.blendEnable = target.blend_enable ? VK_TRUE : VK_FALSE;
        blend.srcColorBlendFactor = ToVkBlend(target.src_blend);
        blend.dstColorBlendFactor = ToVkBlend(target.dest_blend);
        blend.colorBlendOp = ToVkBlendOp(target.blend_op);
        blend.srcAlphaBlendFactor = ToVkBlend(target.src_blend_alpha);
        blend.dstAlphaBlendFactor = ToVkBlend(target.dest_blend_alpha);
        blend.alphaBlendOp = ToVkBlendOp(target.blend_op_alpha);
        blend.colorWriteMask =
            (target.write_mask & 1 ? VK_COLOR_COMPONENT_R_BIT : 0) |
            (target.write_mask & 2 ? VK_COLOR_COMPONENT_G_BIT : 0) |
            (target.write_mask & 4 ? VK_COLOR_COMPONENT_B_BIT : 0) |
            (target.write_mask & 8 ? VK_COLOR_COMPONENT_A_BIT : 0);
    }
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = target_count;
    color_blend.pAttachments = blend_attachments.data();
    for (int i = 0; i < 4; ++i) color_blend.blendConstants[i] = draw.blend_factor[i];
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                             VK_DYNAMIC_STATE_SCISSOR,
                                             VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 3;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    if (fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info, nullptr,
                                     &pipeline) != VK_SUCCESS) {
        result.error = "vkCreateGraphicsPipelines failed";
        cleanup();
        return result;
    }
    result.pipeline_created = true;

    VkCommandBuffer command_buffer = device->AllocateCommandBuffer(&error);
    VkFence fence = command_buffer ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
    if (!command_buffer || !fence) {
        if (command_buffer) device->FreeCommandBuffer(command_buffer);
        if (fence) fn.vkDestroyFence(handle, fence, nullptr);
        result.error = error.empty() ? "Vulkan command buffer/fence creation failed" : error;
        cleanup();
        return result;
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command_buffer, &begin);

    if (use_live_resources) {
        VkImageMemoryBarrier bundle_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        bundle_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        bundle_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        bundle_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bundle_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bundle_barrier.image = bundle_image;
        bundle_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bundle_barrier.subresourceRange.levelCount = 1;
        bundle_barrier.subresourceRange.layerCount = 1;
        bundle_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &bundle_barrier);
        VkBufferImageCopy bundle_copy{};
        bundle_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bundle_copy.imageSubresource.layerCount = 1;
        bundle_copy.imageExtent = {bundle_width, bundle_height, 1};
        fn.vkCmdCopyImageToBuffer(command_buffer, bundle_image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  live_bundle.buffer, 1, &bundle_copy);
        VkBufferMemoryBarrier bundle_read{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        bundle_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bundle_read.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                                    VK_ACCESS_INDEX_READ_BIT |
                                    VK_ACCESS_UNIFORM_READ_BIT;
        bundle_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bundle_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bundle_read.buffer = live_bundle.buffer;
        bundle_read.offset = 0;
        bundle_read.size = live_offsets->bundle_size;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                0, 0, nullptr, 1, &bundle_read, 0, nullptr);
    }

    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = color_image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {draw.width, draw.height, 1};
    if (use_live_before) {
        VkImageMemoryBarrier before_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        before_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        before_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        before_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        before_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        before_barrier.image = before_image;
        before_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        before_barrier.subresourceRange.levelCount = 1;
        before_barrier.subresourceRange.layerCount = 1;
        before_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &before_barrier);
        VkImageCopy image_copy{};
        image_copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        image_copy.srcSubresource.layerCount = 1;
        image_copy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        image_copy.dstSubresource.layerCount = 1;
        image_copy.extent = {draw.width, draw.height, 1};
        fn.vkCmdCopyImage(command_buffer, before_image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, color_image.image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &image_copy);
    } else {
        fn.vkCmdCopyBufferToImage(command_buffer, color_upload.buffer, color_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    }
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);

    for (size_t slot = 1; slot < draw.targets.size(); ++slot) {
        VkImageMemoryBarrier extra_barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        extra_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        extra_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        extra_barrier.image = extra_color_images[slot - 1].image;
        extra_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        extra_barrier.subresourceRange.levelCount = 1;
        extra_barrier.subresourceRange.layerCount = 1;
        extra_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        extra_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        extra_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command_buffer,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &extra_barrier);
        VkBufferImageCopy extra_copy{};
        extra_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        extra_copy.imageSubresource.layerCount = 1;
        extra_copy.imageExtent = {draw.width, draw.height, 1};
        fn.vkCmdCopyBufferToImage(command_buffer,
                                  extra_color_uploads[slot - 1].buffer,
                                  extra_color_images[slot - 1].image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &extra_copy);
        extra_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        extra_barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        extra_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        extra_barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command_buffer,
                                VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                0, 0, nullptr, 0, nullptr, 1, &extra_barrier);
    }

    for (size_t t = 0; t < draw.textures.size(); ++t) {
        barrier.image = texture_images[t].image;
        barrier.subresourceRange.levelCount = draw.textures[t].mips;
        // Every array layer / cube face is uploaded, so the layout
        // transitions must cover them all, not just layer 0.
        barrier.subresourceRange.layerCount = draw.textures[t].array;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &barrier);
        VkDeviceSize texture_offset = 0;
        for (uint32_t mip = 0; mip < draw.textures[t].mips; ++mip) {
            const uint32_t mip_width =
                (std::max)(1u, draw.textures[t].width >> mip);
            const uint32_t mip_height =
                (std::max)(1u, draw.textures[t].height >> mip);
            VkBufferImageCopy texture_copy{};
            texture_copy.bufferOffset = texture_offset;
            texture_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            texture_copy.imageSubresource.mipLevel = mip;
            texture_copy.imageSubresource.layerCount = draw.textures[t].array;
            texture_copy.imageExtent = {
                mip_width, mip_height,
                (std::max)(1u, draw.textures[t].depth >> mip)};
            fn.vkCmdCopyBufferToImage(command_buffer, texture_uploads[t].buffer,
                                      texture_images[t].image,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                      &texture_copy);
            texture_offset +=
                TextureDataSize(draw.textures[t].format, mip_width, mip_height) *
                draw.textures[t].array *
                (std::max)(1u, draw.textures[t].depth >> mip);
        }
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                                nullptr, 0, nullptr, 1, &barrier);
    }

    if (draw.has_depth) {
        barrier.image = depth_image.image;
        barrier.subresourceRange.aspectMask =
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.layerCount = 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &barrier);
        VkBufferImageCopy depth_copy{};
        depth_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        depth_copy.imageSubresource.layerCount = 1;
        depth_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
        fn.vkCmdCopyBufferToImage(command_buffer, depth_upload.buffer,
                                  depth_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &depth_copy);
        if (draw.stencil_enable != 0) {
            VkBufferImageCopy stencil_copy{};
            stencil_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
            stencil_copy.imageSubresource.layerCount = 1;
            stencil_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
            fn.vkCmdCopyBufferToImage(command_buffer, stencil_upload.buffer,
                                      depth_image.image,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                      &stencil_copy);
        }
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        VkPipelineStageFlags depth_stage =
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        if (draw.depth_write != 0) {
            depth_stage |= VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        }
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                depth_stage, 0, 0, nullptr, 0, nullptr, 1,
                                &barrier);
    }

    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {draw.width, draw.height};
    fn.vkCmdBeginRenderPass(command_buffer, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    fn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout,
                               0, 1, &sets[0], 0, nullptr);
    fn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout,
                               1, 1, &sets[1], 0, nullptr);
    if (!mapped_bindings.empty()) {
        const VkBuffer vertex_bind_buffer =
            use_live_resources ? live_bundle.buffer : vertex_buffers[0].buffer;
        const VkDeviceSize vertex_offset = use_live_resources
                                               ? live_offsets->vb_offset
                                               : static_cast<VkDeviceSize>(0);
        fn.vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertex_bind_buffer,
                                  &vertex_offset);
        if (!use_live_resources) {
            for (size_t i = 1; i < mapped_bindings.size(); ++i) {
                const VkBuffer slot_buffer = vertex_buffers[i].buffer;
                const VkDeviceSize slot_offset = 0;
                fn.vkCmdBindVertexBuffers(
                    command_buffer, mapped_bindings[i].slot, 1, &slot_buffer,
                    &slot_offset);
            }
        }
    }
    const VkBuffer index_bind_buffer =
        use_live_resources ? live_bundle.buffer : index_buffer.buffer;
    const VkDeviceSize index_offset = use_live_resources
                                          ? live_offsets->ib_offset
                                          : static_cast<VkDeviceSize>(0);
    if (draw.indexed) {
        fn.vkCmdBindIndexBuffer(command_buffer, index_bind_buffer, index_offset,
                                draw.ib_format == 42 ? VK_INDEX_TYPE_UINT32
                                                     : VK_INDEX_TYPE_UINT16);
    }
    VkViewport viewport{draw.viewport_x, draw.viewport_y + draw.viewport_height,
                        draw.viewport_width, -draw.viewport_height, 0.0f, 1.0f};
    if (draw.api == "opengl") {
        // OpenGL's NDC depth is [-1,1] and maps to window depth [0,1], while
        // Vulkan's NDC depth is [0,1]. For z >= 0 the viewport range [0.5,1]
        // reproduces GL's window depth exactly; negative GL z is clipped and
        // remains a documented limit.
        viewport.minDepth = 0.5f;
    }
    if (draw.draw_empty) {
        // Vulkan rejects a zero-sized viewport; nothing is drawn anyway.
        viewport = {0.0f, 1.0f, 1.0f, -1.0f, 0.0f, 1.0f};
    }
    // Split-frame replay: each tile renders only its row band while the
    // full-size images and the full viewport keep coordinate mapping intact.
    uint32_t tile_y0 = 0;
    uint32_t tile_y1 = draw.height;
    if (tile_count > 1) {
        if (tile_index >= tile_count) {
            result.error = "tile index is out of range";
            cleanup();
            return result;
        }
        tile_y0 = static_cast<uint32_t>(static_cast<uint64_t>(draw.height) *
                                       tile_index / tile_count);
        tile_y1 = static_cast<uint32_t>(static_cast<uint64_t>(draw.height) *
                                       (tile_index + 1) / tile_count);
    }
    int32_t scissor_left = 0;
    int32_t scissor_top = static_cast<int32_t>(tile_y0);
    int32_t scissor_right = static_cast<int32_t>(draw.width);
    int32_t scissor_bottom = static_cast<int32_t>(tile_y1);
    if (draw.scissor_enabled) {
        scissor_left = draw.scissor_left;
        scissor_right = draw.scissor_right;
        scissor_top = (std::max)(scissor_top, draw.scissor_top);
        scissor_bottom = (std::min)(scissor_bottom, draw.scissor_bottom);
    }
    if (scissor_right <= scissor_left || scissor_bottom <= scissor_top ||
        draw.scissor_empty) {
        // An empty scissor (or tile intersection) draws nothing; the target
        // already holds the before image.
        scissor_left = 0;
        scissor_top = 0;
        scissor_right = 1;
        scissor_bottom = 1;
    }
    VkRect2D scissor{{scissor_left, scissor_top},
                     {static_cast<uint32_t>(scissor_right - scissor_left),
                      static_cast<uint32_t>(scissor_bottom - scissor_top)}};
    fn.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
    fn.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
    fn.vkCmdSetBlendConstants(command_buffer, draw.blend_factor);
    if (draw.scissor_empty || draw.draw_empty) {
        fn.vkCmdEndRenderPass(command_buffer);
    } else if (draw.indexed) {
        fn.vkCmdDrawIndexed(command_buffer, draw.index_count, 1, draw.start_index,
                            draw.base_vertex, 0);
    } else {
        fn.vkCmdDraw(command_buffer, draw.index_count, 1, draw.start_index, 0);
    }
    if (!draw.scissor_empty && !draw.draw_empty) {
        fn.vkCmdEndRenderPass(command_buffer);
    }
    VkMemoryBarrier to_transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_transfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_transfer, 0, nullptr, 0,
                            nullptr);
    VkBufferImageCopy readback_copy{};
    readback_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    readback_copy.imageSubresource.layerCount = 1;
    readback_copy.imageExtent = {draw.width, draw.height, 1};
    if (use_gpu_checksum) {
        fn.vkCmdFillBuffer(command_buffer, checksum_result.buffer, 0,
                           4 * sizeof(uint32_t), 0);
        VkBufferMemoryBarrier result_fill_barrier{
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        result_fill_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        result_fill_barrier.dstAccessMask =
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        result_fill_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        result_fill_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        result_fill_barrier.buffer = checksum_result.buffer;
        result_fill_barrier.offset = 0;
        result_fill_barrier.size = 4 * sizeof(uint32_t);
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1,
                                &result_fill_barrier, 0, nullptr);
        fn.vkCmdCopyImageToBuffer(command_buffer, color_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  checksum_source.buffer, 1, &readback_copy);
        VkBufferMemoryBarrier source_barrier{
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        source_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        source_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        source_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        source_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        source_barrier.buffer = checksum_source.buffer;
        source_barrier.offset = 0;
        source_barrier.size = VK_WHOLE_SIZE;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1,
                                &source_barrier, 0, nullptr);
        fn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                             checksum_pipeline);
        fn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                   checksum_pipeline_layout, 0, 1, &checksum_set, 0,
                                   nullptr);
        const uint32_t pixel_count = draw.width * draw.height;
        fn.vkCmdDispatch(command_buffer, (pixel_count + 255) / 256, 1, 1);
        if (use_flag) {
            VkBufferMemoryBarrier sums_read_barrier{
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            sums_read_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            sums_read_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            sums_read_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            sums_read_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            sums_read_barrier.buffer = checksum_result.buffer;
            sums_read_barrier.offset = 0;
            sums_read_barrier.size = 4 * sizeof(uint32_t);
            fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr,
                                    1, &sums_read_barrier, 0, nullptr);
            fn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                 flag_pipeline);
            fn.vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       flag_pipeline_layout, 0, 1, &flag_set, 0, nullptr);
            fn.vkCmdPushConstants(command_buffer, flag_pipeline_layout,
                                  VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                  4 * sizeof(uint32_t), expected_checksum->values);
            fn.vkCmdDispatch(command_buffer, 1, 1, 1);
            VkBufferMemoryBarrier flag_read_barrier{
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            flag_read_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            flag_read_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            flag_read_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            flag_read_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            flag_read_barrier.buffer = flag_result.buffer;
            flag_read_barrier.offset = 0;
            flag_read_barrier.size = sizeof(uint32_t);
            fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                                    &flag_read_barrier, 0, nullptr);
            VkImageMemoryBarrier flag_transfer_barrier{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            flag_transfer_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            flag_transfer_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            flag_transfer_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            flag_transfer_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            flag_transfer_barrier.image = flag_image;
            flag_transfer_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            flag_transfer_barrier.subresourceRange.levelCount = 1;
            flag_transfer_barrier.subresourceRange.layerCount = 1;
            flag_transfer_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                    nullptr, 1, &flag_transfer_barrier);
            VkBufferImageCopy flag_copy{};
            flag_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            flag_copy.imageSubresource.layerCount = 1;
            flag_copy.imageExtent = {1, 1, 1};
            fn.vkCmdCopyBufferToImage(command_buffer, flag_result.buffer, flag_image,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                      &flag_copy);
            flag_transfer_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            flag_transfer_barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            flag_transfer_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            flag_transfer_barrier.dstAccessMask =
                VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                    nullptr, 1, &flag_transfer_barrier);
        }
        if (need_checksum_readback) {
            VkBufferMemoryBarrier result_read_barrier{
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            result_read_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            result_read_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            result_read_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            result_read_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            result_read_barrier.buffer = checksum_result.buffer;
            result_read_barrier.offset = 0;
            result_read_barrier.size = 4 * sizeof(uint32_t);
            fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                                    &result_read_barrier, 0, nullptr);
            VkBufferCopy checksum_copy{};
            checksum_copy.size = 4 * sizeof(uint32_t);
            fn.vkCmdCopyBuffer(command_buffer, checksum_result.buffer,
                               checksum_readback.buffer, 1, &checksum_copy);
        }
    } else {
        fn.vkCmdCopyImageToBuffer(command_buffer, color_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer,
                                  1, &readback_copy);
    }
    for (size_t slot = 1; slot < draw.targets.size(); ++slot) {
        VkBufferImageCopy extra_copy{};
        extra_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        extra_copy.imageSubresource.layerCount = 1;
        extra_copy.imageExtent = {draw.width, draw.height, 1};
        fn.vkCmdCopyImageToBuffer(
            command_buffer, extra_color_images[slot - 1].image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            extra_readbacks[slot - 1].buffer, 1, &extra_copy);
    }
    if (draw.has_depth) {
        VkImageMemoryBarrier depth_barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        depth_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        depth_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        depth_barrier.image = depth_image.image;
        // Without separateDepthStencilLayouts the layout transition must
        // cover both aspects of a combined depth/stencil image; the copy
        // below still reads only the depth aspect.
        depth_barrier.subresourceRange.aspectMask =
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        depth_barrier.subresourceRange.levelCount = 1;
        depth_barrier.subresourceRange.layerCount = 1;
        depth_barrier.oldLayout =
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        depth_barrier.srcAccessMask =
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        depth_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fn.vkCmdPipelineBarrier(command_buffer,
                                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                    VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &depth_barrier);
        VkBufferImageCopy depth_copy{};
        depth_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        depth_copy.imageSubresource.layerCount = 1;
        depth_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
        fn.vkCmdCopyImageToBuffer(command_buffer, depth_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  depth_readback.buffer, 1, &depth_copy);
        if (draw.stencil_enable != 0) {
            VkBufferImageCopy stencil_copy{};
            stencil_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
            stencil_copy.imageSubresource.layerCount = 1;
            stencil_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
            fn.vkCmdCopyImageToBuffer(command_buffer, depth_image.image,
                                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                      stencil_readback.buffer, 1,
                                      &stencil_copy);
        }
    }
    if (shared_texture != nullptr) {
        VkImageMemoryBarrier shared_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        shared_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        shared_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        shared_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        shared_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        shared_barrier.image = shared_image;
        shared_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        shared_barrier.subresourceRange.levelCount = 1;
        shared_barrier.subresourceRange.layerCount = 1;
        shared_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &shared_barrier);
        VkImageCopy image_copy{};
        image_copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        image_copy.srcSubresource.layerCount = 1;
        image_copy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        image_copy.dstSubresource.layerCount = 1;
        image_copy.extent = {draw.width, draw.height, 1};
        fn.vkCmdCopyImage(command_buffer, color_image.image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, shared_image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &image_copy);
        shared_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        shared_barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        shared_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        shared_barrier.dstAccessMask =
            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &shared_barrier);
    }
    fn.vkEndCommandBuffer(command_buffer);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command_buffer;
    VkDeviceMemory keyed_memories[5] = {};
    uint64_t acquire_keys[5] = {};
    uint32_t acquire_timeouts[5] = {5000, 5000, 5000, 5000, 5000};
    uint64_t release_keys[5] = {};
    uint32_t keyed_count = 0;
    if (shared_texture != nullptr && shared_keyed_mutex) {
        keyed_memories[keyed_count] = shared_memory;
        acquire_keys[keyed_count] = 0;
        release_keys[keyed_count] = 1;
        ++keyed_count;
        if (use_flag) {
            keyed_memories[keyed_count] = flag_memory;
            acquire_keys[keyed_count] = 0;
            release_keys[keyed_count] = 1;
            ++keyed_count;
        }
        if (use_live_before) {
            keyed_memories[keyed_count] = before_memory;
            acquire_keys[keyed_count] = 1;
            release_keys[keyed_count] = 0;
            ++keyed_count;
        }
        if (use_live_resources) {
            keyed_memories[keyed_count] = bundle_image_memory;
            acquire_keys[keyed_count] = 1;
            release_keys[keyed_count] = 0;
            ++keyed_count;
        }
    }
    VkWin32KeyedMutexAcquireReleaseInfoKHR keyed{
        VK_STRUCTURE_TYPE_WIN32_KEYED_MUTEX_ACQUIRE_RELEASE_INFO_KHR};
    if (keyed_count > 0) {
        keyed.acquireCount = keyed_count;
        keyed.pAcquireSyncs = keyed_memories;
        keyed.pAcquireKeys = acquire_keys;
        keyed.pAcquireTimeouts = acquire_timeouts;
        keyed.releaseCount = keyed_count;
        keyed.pReleaseSyncs = keyed_memories;
        keyed.pReleaseKeys = release_keys;
        submit.pNext = &keyed;
    }
    const auto capture_validation = [&]() {
        result.validation_error_count = instance->validation_error_count();
        g_last_validation_error_count.store(result.validation_error_count);
    };
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    if (submit_result != VK_SUCCESS) {
        result.error = "Vulkan submit failed (" +
                       std::to_string(static_cast<int>(submit_result)) + ")";
        if (instance != nullptr && !instance->first_validation_message().empty()) {
            result.error += ": " + instance->first_validation_message();
        }
        capture_validation();
        fn.vkDeviceWaitIdle(handle);
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command_buffer);
        cleanup();
        return result;
    }
    if (fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, 5000000000ull) != VK_SUCCESS) {
        // The submission may still be in flight (for example a keyed-mutex
        // timeout or device loss). Wait for the queue before reclaiming the
        // fence/command buffer; if the wait also fails, the device is treated
        // as lost and its objects are destroyed explicitly.
        result.error = "Vulkan fence wait failed";
        capture_validation();
        fn.vkDeviceWaitIdle(handle);
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command_buffer);
        cleanup();
        return result;
    }
    result.render_ok = true;
    // Capture on the returned object rather than relying on a destructor guard,
    // which can miss the return copy when NRVO is not applied (Debug builds).
    capture_validation();
    if (need_checksum_readback) {
        if (checksum_readback.mapped != nullptr) {
            GpuChecksum checksum;
            std::memcpy(checksum.values, checksum_readback.mapped,
                        sizeof(checksum.values));
            result.gpu_checksum = checksum;
            result.gpu_checksum_ok = true;
            if (gpu_checksum_output != nullptr) *gpu_checksum_output = checksum;
        } else {
            result.render_ok = false;
            result.error = "GPU checksum readback buffer was not mapped";
        }
    } else if (!use_gpu_checksum) {
        // The replay renders one layer, even when the capture holds several.
        const size_t rendered_bytes =
            draw.rtv_layers > 0 ? draw.before.size() / draw.rtv_layers
                               : draw.before.size();
        result.pixels.assign(static_cast<const uint8_t*>(readback.mapped),
                             static_cast<const uint8_t*>(readback.mapped) +
                                 rendered_bytes);
    }
    result.target_pixels.clear();
    if (readback.mapped != nullptr) {
        const auto* base = static_cast<const uint8_t*>(readback.mapped);
        const size_t rendered_bytes =
            draw.rtv_layers > 0 ? draw.before.size() / draw.rtv_layers
                               : draw.before.size();
        result.target_pixels.emplace_back(base, base + rendered_bytes);
    }
    for (size_t slot = 1; slot < draw.targets.size(); ++slot) {
        if (extra_readbacks[slot - 1].mapped == nullptr) continue;
        const auto* target_base =
            static_cast<const uint8_t*>(extra_readbacks[slot - 1].mapped);
        result.target_pixels.emplace_back(
            target_base, target_base + draw.targets[slot].before.size());
    }
    if (draw.has_depth && depth_readback.mapped != nullptr) {
        const auto* rendered =
            static_cast<const uint8_t*>(depth_readback.mapped);
        const size_t samples =
            static_cast<size_t>(draw.depth_width) * draw.depth_height;
        result.depth_rendered_checksum =
            vultra::checksum::Fnv1a64(rendered, samples * 4);
        result.depth_pixels.assign(rendered, rendered + samples * 4);
        if (draw.has_depth_after) {
            const std::vector<uint8_t> reference = PackDepthAspect(
                draw.depth_format, draw.depth_width, draw.depth_height,
                draw.depth_after);
            if (reference.size() == samples * 4) {
                result.depth_compare_ran = true;
                result.depth_reference_checksum =
                    vultra::checksum::Fnv1a64(reference.data(), reference.size());
                for (size_t i = 0; i < samples; ++i) {
                    if (tile_count > 1) {
                        const uint32_t row = static_cast<uint32_t>(
                            i / draw.depth_width);
                        if (row < tile_y0 || row >= tile_y1) continue;
                    }
                    float expected = 0.0f;
                    float actual = 0.0f;
                    std::memcpy(&expected, reference.data() + i * 4, 4);
                    std::memcpy(&actual, rendered + i * 4, 4);
                    const float delta = std::fabs(expected - actual);
                    // OpenGL captures come from a D24 depth buffer, whose
                    // quantization is one float ULP away from the replay's
                    // D32 value; the maximum delta is still reported.
                    const float tolerance = draw.api == "opengl" ? 1e-6f : 0.0f;
                    if (delta > tolerance) ++result.depth_mismatched_samples;
                    if (delta > result.depth_max_delta) {
                        result.depth_max_delta = delta;
                    }
                }
                result.depth_match = result.depth_mismatched_samples == 0;
            }
        }
    }
    if (draw.has_depth && draw.stencil_enable != 0 &&
        stencil_readback.mapped != nullptr) {
        const auto* rendered_stencil =
            static_cast<const uint8_t*>(stencil_readback.mapped);
        const size_t samples =
            static_cast<size_t>(draw.depth_width) * draw.depth_height;
        result.stencil_rendered_checksum =
            vultra::checksum::Fnv1a64(rendered_stencil, samples);
        if (draw.has_depth_after) {
            const std::vector<uint8_t> reference = PackStencilAspect(
                draw.depth_format, draw.depth_width, draw.depth_height,
                draw.depth_after);
            if (reference.size() == samples) {
                result.stencil_compare_ran = true;
                result.stencil_reference_checksum = vultra::checksum::Fnv1a64(
                    reference.data(), reference.size());
                for (size_t i = 0; i < samples; ++i) {
                    if (tile_count > 1) {
                        const uint32_t row =
                            static_cast<uint32_t>(i / draw.depth_width);
                        if (row < tile_y0 || row >= tile_y1) continue;
                    }
                    if (rendered_stencil[i] != reference[i]) {
                        ++result.stencil_mismatched_samples;
                    }
                }
                result.stencil_match = result.stencil_mismatched_samples == 0;
            }
        }
    }
    device->FreeCommandBuffer(command_buffer);
    fn.vkDestroyFence(handle, fence, nullptr);
    cleanup();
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
                                         const std::string& ps_dxbc_path, bool validation,
                                         bool use_external_backend) {
    GameShaderProbeResult result;
    result.outcome = "game-shader-probe";
    result.validation_requested = validation;
    result.translated_vs = vs_dxbc_path.empty() ? "harness-vs" : "supplied-vs";
    result.translator = use_external_backend ? "external-backend" : "hand-written";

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

    std::vector<uint8_t> external_vs_spirv;
    std::vector<uint8_t> external_ps_spirv;
    std::vector<uint8_t> external_uniform0;
    std::vector<uint8_t> external_uniform1;
    if (use_external_backend) {
        if (vs_bytes.empty()) {
            result.outcome = "setup-failed";
            result.error = "external translation requires --game-vs-dxbc <path>";
            return result;
        }
        DxbcSpirvRequest vs_request;
        vs_request.dxbc = vs_bytes;
        // Informational only: dxbc-spirv detects the bytecode version itself.
        vs_request.profile = "vs_5_0";
        vs_request.timeout_ms = 30000;
        auto vs_translation = TranslateDxbcToSpirv(vs_request);
        result.backend_name = vs_translation.backend_name;
        result.backend_path = vs_translation.backend_path;
        result.backend_arguments = vs_translation.backend_arguments;
        if (!vs_translation.success) {
            result.outcome = "translation-failed";
            result.error = "external vertex shader translation failed (" +
                           vs_translation.outcome + ")";
            result.error_detail = vs_translation.error;
            return result;
        }

        DxbcSpirvRequest ps_request;
        ps_request.dxbc = ps_bytes;
        ps_request.profile = "ps_5_0";
        ps_request.timeout_ms = 30000;
        auto ps_translation = TranslateDxbcToSpirv(ps_request);
        if (!ps_translation.success) {
            result.outcome = "translation-failed";
            result.error = "external pixel shader translation failed (" +
                           ps_translation.outcome + ")";
            result.error_detail = ps_translation.error;
            return result;
        }

        external_vs_spirv = std::move(vs_translation.spirv);
        external_ps_spirv = std::move(ps_translation.spirv);
        const auto uniform = GameMatrixIdentityUniformData();
        constexpr size_t kCb0Bytes = 64;
        if (uniform.size() < kCb0Bytes) {
            result.outcome = "setup-failed";
            result.error = "identity constant-buffer data is too small";
            return result;
        }
        external_uniform0.assign(uniform.begin(), uniform.begin() + kCb0Bytes);
        external_uniform1.assign(uniform.begin() + kCb0Bytes, uniform.end());
    }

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
    std::vector<uint8_t> ps_spirv;
    std::vector<uint8_t> uniform_data;
    std::vector<uint8_t> uniform_data1;
    if (use_external_backend) {
        vs_spirv = std::move(external_vs_spirv);
        ps_spirv = std::move(external_ps_spirv);
        uniform_data = std::move(external_uniform0);
        uniform_data1 = std::move(external_uniform1);
    } else if (!vs_bytes.empty()) {
        vs_spirv.assign(vultra::shaders::game_matrix_vert.begin(),
                        vultra::shaders::game_matrix_vert.end());
        ps_spirv.assign(vultra::shaders::game_passthrough_frag.begin(),
                        vultra::shaders::game_passthrough_frag.end());
        uniform_data = GameMatrixIdentityUniformData();
    } else {
        vs_spirv.assign(vultra::shaders::game_passthrough_vert.begin(),
                        vultra::shaders::game_passthrough_vert.end());
        ps_spirv.assign(vultra::shaders::game_passthrough_frag.begin(),
                        vultra::shaders::game_passthrough_frag.end());
    }
    result.vs_spirv_bytes = static_cast<uint32_t>(vs_spirv.size());
    result.ps_spirv_bytes = static_cast<uint32_t>(ps_spirv.size());
    result.vs_spirv_hash = HexHash(checksum::Fnv1a64(vs_spirv.data(), vs_spirv.size()));
    result.ps_spirv_hash = HexHash(checksum::Fnv1a64(ps_spirv.data(), ps_spirv.size()));
    const VulkanRenderResult render =
        RenderSpirv(vs_spirv, ps_spirv, "main", "main", validation,
                    {0.1f, 0.2f, 0.3f, 1.0f}, uniform_data,
                    kWidth, kHeight, 3, 1, 0, -1, {}, 0, 0, 0, {},
                    uniform_data1, use_external_backend);
    result.vulkan_gpu = render.gpu_name;
    result.validation_enabled = render.validation_enabled;
    result.validation_note = render.validation_note;
    result.pipeline_created = render.pipeline_created;
    result.render_ok = render.render_ok;
    result.denorm_fallback = render.denorm_fallback;
    result.validation_error_count = render.validation_error_count;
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
    } else if (result.reference_available && result.pipeline_created && result.render_ok) {
        result.error_detail = "reference/render extent mismatch";
    }

    result.validation_clean =
        !validation ||
        (result.validation_enabled && result.validation_error_count == 0);
    result.success = result.reference_available && result.pipeline_created && result.render_ok &&
                     result.comparison_ran && result.pixels_match &&
                     result.validation_clean;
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
        } else if (!result.validation_clean) {
            result.error = result.validation_enabled
                               ? "Vulkan validation reported errors"
                               : "Vulkan validation was requested but not enabled";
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
    root.Set("translator", result.translator);
    root.Set("backend_name", result.backend_name);
    root.Set("backend_path", result.backend_path);
    root.Set("backend_arguments", result.backend_arguments);
    root.Set("vs_dxbc_path", result.vs_dxbc_path);
    root.Set("vs_dxbc_bytes", result.vs_dxbc_bytes);
    root.Set("vs_dxbc_hash", result.vs_dxbc_hash);
    root.Set("ps_dxbc_path", result.ps_dxbc_path);
    root.Set("ps_dxbc_bytes", result.ps_dxbc_bytes);
    root.Set("ps_dxbc_hash", result.ps_dxbc_hash);
    root.Set("vs_spirv_bytes", result.vs_spirv_bytes);
    root.Set("ps_spirv_bytes", result.ps_spirv_bytes);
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
    root.Set("denorm_flush_fallback", result.denorm_fallback);
    root.Set("validation_requested", result.validation_requested);
    root.Set("validation_enabled", result.validation_enabled);
    root.Set("validation_clean", result.validation_clean);
    root.Set("validation_error_count", result.validation_error_count);
    root.Set("validation_note", result.validation_note);
    if (result.translator == "external-backend") {
        root.Set("note",
                 "Prototype real-game VS/PS translation through the external DXBC-to-SPIR-V "
                 "backend. The supplied DXBC is used unchanged in the D3D11 reference app and "
                 "translated by the configured external backend for Vulkan; both exercise the "
                 "same 256x256 harness scene and compare BGRA/RGBA pixels. Devices that do not "
                 "support DenormFlushToZero get the 32-bit execution mode stripped, reported by "
                 "denorm_flush_fallback; that is not an exact float-control match. No backend "
                 "binary is embedded or redistributed.");
    } else if (result.translated_vs == "supplied-vs") {
        root.Set("note",
                 "Prototype real-game VS/PS translation. The supplied DXBC vertex and pixel "
                 "shaders are used unchanged in the D3D11 reference app; game_matrix.vert and "
                 "game_passthrough.frag are the hand-written Vulkan translations. D3D11 uses "
                 "POSITION/COLOR and identity CB0/CB1; both exercise the same 256x256 harness "
                 "scene and compare BGRA/RGBA pixels. A supplied control VS may change the "
                 "reference geometry; vs_dxbc_hash identifies it. The bytecode is supplied "
                 "externally and is not embedded or redistributed.");
    } else {
        root.Set("note",
                 "Prototype real-game pixel-shader translation. The supplied DXBC pixel shader "
                 "is used unchanged in the D3D11 reference app; game_passthrough.frag is the "
                 "hand-written Vulkan translation. The harness vertex shader emits a constant "
                 "color; both render the same fullscreen triangle and compare BGRA/RGBA pixels. "
                 "The bytecode is supplied externally and is not embedded or redistributed.");
    }
    return root;
}

float HalfToFloat(uint16_t half) {
    const int exponent = (half >> 10) & 0x1F;
    const int mantissa = half & 0x3FF;
    float value = 0.0f;
    if (exponent == 0) {
        value = std::ldexp(static_cast<float>(mantissa), -24);
    } else if (exponent != 31) {
        value = std::ldexp(static_cast<float>(mantissa | 0x400), exponent - 25);
    }
    return (half & 0x8000u) != 0 ? -value : value;
}

uint32_t HalfAt(const std::vector<uint8_t>& bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 8);
}

CapturedDrawPixelComparison CompareCapturedDrawPixels(
    const std::vector<uint8_t>& reference, const std::vector<uint8_t>& rendered) {
    CapturedDrawPixelComparison comparison;
    if (reference.size() != rendered.size() || reference.size() % 4 != 0) {
        comparison.max_delta = 255;
        comparison.mismatched_pixels =
            static_cast<uint32_t>((std::max)(reference.size(), rendered.size()) / 4);
        return comparison;
    }
    for (size_t i = 0; i < reference.size(); i += 4) {
        uint32_t pixel_delta = 0;
        for (size_t channel = 0; channel < 4; ++channel) {
            const int difference = static_cast<int>(rendered[i + channel]) -
                                   static_cast<int>(reference[i + channel]);
            const uint32_t magnitude =
                static_cast<uint32_t>(difference < 0 ? -difference : difference);
            if (magnitude > pixel_delta) pixel_delta = magnitude;
        }
        if (pixel_delta != 0) ++comparison.mismatched_pixels;
        if (pixel_delta > comparison.max_delta) comparison.max_delta = pixel_delta;
    }
    comparison.exact = comparison.mismatched_pixels == 0;
    return comparison;
}

bool IsDepthBackgroundCapture(const std::string& capture_dir) {
    const std::filesystem::path root = platform::WideFromUtf8(capture_dir);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) return false;
    const auto values = ParseTokens(manifest);
    const auto vs = values.find("vs");
    const auto ps = values.find("ps");
    const auto texture = values.find("texture_format");
    const auto depth = values.find("dsv_ok");
    const auto type = values.find("type");
    return vs != values.end() && vs->second == "0x9d5a11256c26965a" &&
           ps != values.end() && ps->second == "0xd8e97a3256713781" &&
           texture != values.end() && texture->second == "77" &&
           depth != values.end() && depth->second == "1" &&
           type != values.end() && type->second == "DrawIndexed";
}

bool IsApertureSpriteCapture(const std::string& capture_dir) {
    const std::filesystem::path root = platform::WideFromUtf8(capture_dir);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) return false;
    const auto values = ParseTokens(manifest);
    const auto vs = values.find("vs");
    const auto ps = values.find("ps");
    const auto texture = values.find("texture_format");
    const auto type = values.find("type");
    return vs != values.end() && vs->second == "0x6fcd67ae46a8a71f" &&
           ps != values.end() && ps->second == "0x919ce09b6e36b718" &&
           texture != values.end() && texture->second == "72" &&
           type != values.end() && type->second == "DrawIndexed";
}

bool IsColorDrawCapture(const std::string& capture_dir) {
    const std::filesystem::path root = platform::WideFromUtf8(capture_dir);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) return false;
    const auto values = ParseTokens(manifest);
    const auto texture = values.find("texture_ok");
    const auto elements = values.find("input_elements");
    const auto type = values.find("type");
    if (texture == values.end() || texture->second != "0" ||
        elements == values.end() || elements->second != "2" ||
        type == values.end() || type->second != "DrawIndexed") {
        return false;
    }
    std::string layout;
    if (!ReadText(root / "input_layout.txt", &layout)) return false;
    bool position = false;
    bool color = false;
    std::istringstream stream(layout);
    std::string line;
    while (std::getline(stream, line)) {
        const auto tokens = ParseTokens(line);
        const auto semantic = tokens.find("semantic");
        const auto index = tokens.find("semantic_index");
        if (semantic == tokens.end()) continue;
        if (SemanticIs(semantic->second, "POSITION") &&
            (index == tokens.end() || index->second == "0")) {
            position = true;
        }
        if (SemanticIs(semantic->second, "COLOR") &&
            (index == tokens.end() || index->second == "0")) {
            color = true;
        }
    }
    return position && color;
}

const gpu::GpuInfo* SelectReplayGpu(const std::vector<gpu::GpuInfo>& gpus, int gpu_index,
                                    std::string* error) {
    std::vector<const gpu::GpuInfo*> usable;
    for (const auto& gpu : gpus) {
        if (gpu.usable_for_benchmark()) usable.push_back(&gpu);
    }
    if (usable.empty()) {
        *error = "no usable Vulkan GPU found";
        return nullptr;
    }
    if (gpu_index < 0) return usable.front();
    if (static_cast<size_t>(gpu_index) >= usable.size()) {
        *error = "Vulkan GPU index " + std::to_string(gpu_index) + " is out of range (" +
                 std::to_string(usable.size()) + " usable GPUs)";
        return nullptr;
    }
    return usable[static_cast<size_t>(gpu_index)];
}

bool LoadShaderFromInventory(const std::string& directory,
                             const std::string& stage,
                             const std::string& hash,
                             std::vector<uint8_t>* bytes,
                             std::string* error) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    const auto inventory = ReadShaderInventory(root);
    if (!inventory.complete) {
        *error = inventory.error.empty() ? "shader inventory is incomplete"
                                         : inventory.error;
        return false;
    }
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "shader inventory manifest.txt is missing";
        return false;
    }
    std::string file;
    uint32_t declared_size = 0;
    std::istringstream stream(manifest);
    std::string line;
    while (std::getline(stream, line)) {
        const auto tokens = ParseTokens(line);
        const auto stage_it = tokens.find("stage");
        const auto hash_it = tokens.find("hash");
        const auto file_it = tokens.find("file");
        if (stage_it == tokens.end() || hash_it == tokens.end() ||
            file_it == tokens.end()) {
            continue;
        }
        if (stage_it->second == stage && hash_it->second == hash) {
            if (!ParseU32(tokens, "size", &declared_size)) {
                *error = "shader inventory entry has no valid size";
                return false;
            }
            file = file_it->second;
            break;
        }
    }
    if (file.empty()) {
        *error = "shader inventory has no matching " + stage + " hash " + hash;
        return false;
    }
    if (file == "." || file == ".." || file.find('\\') != std::string::npos ||
        file.find('/') != std::string::npos || file.find(':') != std::string::npos) {
        *error = "shader inventory file is not a safe filename";
        return false;
    }
    if (!ReadFile(root / file, bytes) || bytes->empty()) {
        *error = "shader inventory file could not be read: " + file;
        return false;
    }
    if (bytes->size() != declared_size) {
        *error = "shader inventory file size mismatch: " + file;
        return false;
    }
    const std::string actual_hash =
        HexHash(checksum::Fnv1a64(bytes->data(), bytes->size()));
    if (_stricmp(actual_hash.c_str(), hash.c_str()) != 0) {
        *error = "shader inventory file hash mismatch: " + file;
        return false;
    }
    return true;
}

bool LoadLiveShaderPair(const CapturedDrawData& draw,
                        std::vector<uint8_t>* vs_spirv,
                        std::vector<uint8_t>* ps_spirv, bool* external,
                        std::string* error) {
    wchar_t text[8] = {};
    DWORD length = GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_EXTERNAL", text, 8);
    const bool use_external = length == 1 && text[0] == L'1';
    if (external) *external = use_external;
    if (!use_external) {
        g_last_live_translator = "hand-written";
        g_last_live_backend_path.clear();
        vs_spirv->assign(vultra::shaders::unity_sprite_vert.begin(),
                         vultra::shaders::unity_sprite_vert.end());
        ps_spirv->assign(vultra::shaders::unity_sprite_frag.begin(),
                         vultra::shaders::unity_sprite_frag.end());
        return true;
    }
    g_last_live_translator = "external-backend-error";
    g_last_live_backend_path.clear();
    wchar_t directory[MAX_PATH] = {};
    length = GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_SHADER_DIR", directory,
                                     MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        *error =
            "VULTRA_LIVE_RENDER_SHADER_DIR is required for external live shaders";
        return false;
    }
    const std::string shader_dir = platform::Utf8FromWide(directory);
    std::vector<uint8_t> vs_dxbc;
    std::vector<uint8_t> ps_dxbc;
    if (!LoadShaderFromInventory(shader_dir, "vs", draw.vs_hash, &vs_dxbc, error) ||
        !LoadShaderFromInventory(shader_dir, "ps", draw.ps_hash, &ps_dxbc, error)) {
        return false;
    }
    DxbcSpirvRequest vs_request;
    vs_request.dxbc = std::move(vs_dxbc);
    vs_request.profile = "vs_5_0";
    auto vs_translation = TranslateDxbcToSpirv(vs_request);
    if (!vs_translation.success) {
        *error = "external live VS translation failed (" + vs_translation.outcome +
                 "): " + vs_translation.error;
        return false;
    }
    DxbcSpirvRequest ps_request;
    ps_request.dxbc = std::move(ps_dxbc);
    ps_request.profile = "ps_5_0";
    auto ps_translation = TranslateDxbcToSpirv(ps_request);
    if (!ps_translation.success) {
        *error = "external live PS translation failed (" + ps_translation.outcome +
                 "): " + ps_translation.error;
        return false;
    }
    *vs_spirv = std::move(vs_translation.spirv);
    *ps_spirv = std::move(ps_translation.spirv);
    g_last_live_translator = "external-backend";
    g_last_live_backend_path = vs_translation.backend_path;
    return true;
}


// The hand-written Unity pair is only valid for its own hashes; the external
// backend translates whatever the capture contains.
bool LoadLiveShaderPairChecked(const CapturedDrawData& draw,
                               std::vector<uint8_t>* vs_spirv,
                               std::vector<uint8_t>* ps_spirv, bool* external,
                               std::string* error) {
    if (!LoadLiveShaderPair(draw, vs_spirv, ps_spirv, external, error)) {
        return false;
    }
    constexpr const char* kUnityVsHash = "0x6ac4a20eccdabf3f";
    constexpr const char* kUnityPsHash = "0x376df559ebf1cde2";
    if (!*external &&
        (draw.vs_hash != kUnityVsHash || draw.ps_hash != kUnityPsHash)) {
        if (error) *error = "no translated shader pair for the captured VS/PS hashes";
        return false;
    }
    return true;
}
CapturedDrawReplayResult RunCapturedDrawReplay(const std::string& capture_dir, bool validation,
                                               bool control, bool perturb_texture,
                                               bool perturb_ubo, int gpu_index,
                                               const std::string& shader_dir,
                                               bool external_backend,
                                               uint32_t tile_count,
                                               const std::vector<int>& tile_gpus,
                                               bool tile_parallel,
                                               bool edge_tolerance,
                                               bool interpolation_tolerance) {
    CapturedDrawReplayResult result;
    result.outcome = "game-draw-replay";
    result.capture_dir = capture_dir;
    result.shader_dir = shader_dir;
    result.translator = external_backend ? "external-backend" : "hand-written";
    result.validation_requested = validation;
    result.validation_clean = !validation;
    result.control = control;
    result.perturb_texture = perturb_texture;
    result.perturb_ubo = perturb_ubo;

    if (external_backend) {
        if (shader_dir.empty()) {
            result.outcome = "setup-failed";
            result.error = "external draw replay requires --draw-replay-shader-dir <dir>";
            return result;
        }
        if (control || perturb_texture || perturb_ubo) {
            result.outcome = "unsupported-capture";
            result.error = "external draw replay does not support control/perturbation modes";
            return result;
        }
        // Specialized fixtures stay on their hand-written paths; in external
        // mode the generic path attempts them instead (it fails closed with a
        // specific loader error when it cannot replay them).
    }

    if (!external_backend && IsDepthBackgroundCapture(capture_dir)) {
        if (perturb_texture || perturb_ubo) {
            result.outcome = "unsupported-capture";
            result.error =
                "texture/UBO perturbations require the textured Unity draw replay";
            return result;
        }
        CapturedDrawReplayResult specialized =
            RunCapturedDepthBackgroundReplay(capture_dir, validation, control,
                                             gpu_index);
        specialized.translator = result.translator;
        specialized.shader_dir = result.shader_dir;
        return specialized;
    }
    if (!external_backend && IsApertureSpriteCapture(capture_dir)) {
        if (perturb_texture || perturb_ubo) {
            result.outcome = "unsupported-capture";
            result.error =
                "texture/UBO perturbations require the textured Unity draw replay";
            return result;
        }
        CapturedDrawReplayResult specialized =
            RunCapturedApertureSpriteReplay(capture_dir, validation, control,
                                            gpu_index);
        specialized.translator = result.translator;
        specialized.shader_dir = result.shader_dir;
        return specialized;
    }
    if (!external_backend && IsColorDrawCapture(capture_dir)) {
        if (perturb_texture || perturb_ubo) {
            result.outcome = "unsupported-capture";
            result.error = "texture/UBO perturbations require the textured Unity draw replay";
            return result;
        }
        CapturedDrawReplayResult specialized =
            RunCapturedColorDrawReplay(capture_dir, validation, control,
                                       gpu_index);
        specialized.translator = result.translator;
        specialized.shader_dir = result.shader_dir;
        return specialized;
    }

    CapturedDrawData draw;
    std::string error;
    if (!LoadCapturedDraw(capture_dir, &draw, &error)) {
        result.error = error;
        result.outcome = "unsupported-capture";
        return result;
    }
    result.draw_index = draw.draw_index;
    result.draw_type = draw.draw_type;
    result.index_count = draw.index_count;
    result.start_index = draw.start_index;
    result.base_vertex = draw.base_vertex;
    result.width = draw.width;
    result.height = draw.height;
    result.rtv_samples = draw.rtv_samples;
    result.viewport_x = draw.viewport_x;
    result.viewport_y = draw.viewport_y;
    result.viewport_width = draw.viewport_width;
    result.viewport_height = draw.viewport_height;
    result.vs_dxbc_hash = draw.vs_hash;
    result.ps_dxbc_hash = draw.ps_hash;
    bool rt_srgb = false;
    const VkFormat rt_format = ToVkFormat(draw.rtv_format, &rt_srgb);
    result.format = rt_format == VK_FORMAT_R8G8B8A8_SRGB     ? "R8G8B8A8_UNORM_SRGB"
                    : rt_format == VK_FORMAT_R8G8B8A8_UNORM  ? "R8G8B8A8_UNORM"
                    : rt_format == VK_FORMAT_B8G8R8A8_SRGB   ? "B8G8R8A8_UNORM_SRGB"
                    : rt_format == VK_FORMAT_B8G8R8A8_UNORM  ? "B8G8R8A8_UNORM"
                                                             : "UNKNOWN";

    constexpr const char* kUnityVsHash = "0x6ac4a20eccdabf3f";
    constexpr const char* kUnityPsHash = "0x376df559ebf1cde2";
    const bool d3d9_capture = draw.api == "d3d9";
    bool d3d9_external_layout = false;
    if (!external_backend && !d3d9_capture) {
        bool attribute_present[4] = {};
        for (const auto& attribute : draw.attributes) {
            if (attribute.location < 4) attribute_present[attribute.location] = true;
        }
        if (!attribute_present[0] || !attribute_present[1] ||
            !attribute_present[2]) {
            result.error =
                "the hand-written replay requires POSITION/COLOR/TEXCOORD0";
            result.outcome = "unsupported-capture";
            return result;
        }
    }
    if (!external_backend && !d3d9_capture &&
        (draw.vs_hash != kUnityVsHash || draw.ps_hash != kUnityPsHash)) {
        result.error = "no translated shader pair for the captured VS/PS hashes";
        result.outcome = "unsupported-shaders";
        return result;
    }
    if (perturb_texture) {
        if (draw.texture_format == 28 || draw.texture_format == 29) {
            for (size_t i = 0; i + 3 < draw.texture_data.size(); i += 4) {
                draw.texture_data[i] = 255;
                draw.texture_data[i + 1] = 0;
                draw.texture_data[i + 2] = 255;
                draw.texture_data[i + 3] = 255;
            }
        } else if (draw.texture_format == 87 || draw.texture_format == 91) {
            for (size_t i = 0; i + 3 < draw.texture_data.size(); i += 4) {
                draw.texture_data[i] = 0;
                draw.texture_data[i + 1] = 0;
                draw.texture_data[i + 2] = 255;
                draw.texture_data[i + 3] = 255;
            }
        } else {
            result.error = "texture perturbation requires an RGBA8/BGRA8 capture";
            result.outcome = "unsupported-capture";
            return result;
        }
    }
    if (perturb_ubo) {
        uint8_t* element = draw.constant_buffers[2].data() + 17 * 16;
        float scale = 0.0f;
        std::memcpy(&scale, element, sizeof(scale));
        scale *= 0.5f;
        std::memcpy(element, &scale, sizeof(scale));
    }
    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> ps_spirv;
    if (d3d9_capture) {
        // D3D9 bytecode is not DXBC. Translate the captured token streams with
        // the D3D9 subset translator; the one hand-mapped shader pair remains
        // as a fallback for captures without a shader inventory.
        constexpr const char* kD3d9VsHash = "0x891098b6c9851271";
        constexpr const char* kD3d9PsHash = "0xd9cec8fe8ad42dfe";
        std::vector<uint8_t> vs_d3d9;
        std::vector<uint8_t> ps_d3d9;
        std::string inventory_error;
        bool translated = false;
        if (!shader_dir.empty() &&
            LoadShaderFromInventory(shader_dir, "vs", draw.vs_hash, &vs_d3d9,
                                    &inventory_error) &&
            LoadShaderFromInventory(shader_dir, "ps", draw.ps_hash, &ps_d3d9,
                                    &inventory_error)) {
            const D3d9ShaderTranslation vs_translation =
                TranslateD3d9Shader(vs_d3d9, false);
            const D3d9ShaderTranslation ps_translation =
                TranslateD3d9Shader(ps_d3d9, true);
            if (vs_translation.success && ps_translation.success) {
                vs_spirv = vs_translation.spirv;
                ps_spirv = ps_translation.spirv;
                translated = true;
                d3d9_external_layout = true;
                result.translator = "d3d9-subset";
            } else {
                inventory_error =
                    "vs_ok=" + std::to_string(vs_translation.success ? 1 : 0) +
                    " vs_err='" + vs_translation.error + "'" +
                    " ps_ok=" + std::to_string(ps_translation.success ? 1 : 0) +
                    " ps_err='" + ps_translation.error + "'";
            }
        }
        if (!translated) {
            if (draw.vs_hash != kD3d9VsHash || draw.ps_hash != kD3d9PsHash) {
                result.error = "no D3D9 translation for the captured shader pair" +
                               (inventory_error.empty()
                                    ? std::string()
                                    : ": " + inventory_error);
                result.outcome = "unsupported-shaders";
                return result;
            }
            vs_spirv.assign(vultra::shaders::d3d9_probe_vert.begin(),
                            vultra::shaders::d3d9_probe_vert.end());
            ps_spirv.assign(vultra::shaders::d3d9_probe_frag.begin(),
                            vultra::shaders::d3d9_probe_frag.end());
            result.translator = "d3d9-hand-written";
            result.error_detail = inventory_error;
        }
    } else if (draw.api == "opengl") {
        // The captured GLSL sources go through the external glslc boundary.
        if (shader_dir.empty()) {
            result.outcome = "unsupported-shaders";
            result.error =
                "OpenGL capture replay requires --draw-replay-shader-dir";
            return result;
        }
        std::vector<uint8_t> vs_glsl;
        std::vector<uint8_t> ps_glsl;
        std::string inventory_error;
        if (!LoadShaderFromInventory(shader_dir, "vs", draw.vs_hash, &vs_glsl,
                                     &inventory_error) ||
            !LoadShaderFromInventory(shader_dir, "ps", draw.ps_hash, &ps_glsl,
                                     &inventory_error)) {
            result.outcome = "unsupported-shaders";
            result.error = inventory_error;
            return result;
        }
        GlslSpirvRequest vs_request;
        vs_request.source.assign(vs_glsl.begin(), vs_glsl.end());
        vs_request.pixel_stage = false;
        auto vs_translation = TranslateGlslToSpirv(vs_request);
        result.backend_name = vs_translation.backend_name;
        result.backend_path = vs_translation.backend_path;
        result.backend_arguments = vs_translation.backend_arguments;
        if (!vs_translation.success) {
            result.outcome = "translation-failed";
            result.error = "GLSL vertex shader translation failed (" +
                           vs_translation.outcome + ")";
            result.error_detail = vs_translation.error;
            return result;
        }
        GlslSpirvRequest ps_request;
        ps_request.source.assign(ps_glsl.begin(), ps_glsl.end());
        ps_request.pixel_stage = true;
        auto ps_translation = TranslateGlslToSpirv(ps_request);
        if (!ps_translation.success) {
            result.outcome = "translation-failed";
            result.error = "GLSL pixel shader translation failed (" +
                           ps_translation.outcome + ")";
            result.error_detail = ps_translation.error;
            return result;
        }
        vs_spirv = std::move(vs_translation.spirv);
        ps_spirv = std::move(ps_translation.spirv);
        result.translator = "glsl-external";
        d3d9_external_layout = true;
    } else if (external_backend) {
        std::vector<uint8_t> vs_dxbc;
        std::vector<uint8_t> ps_dxbc;
        std::string shader_error;
        if (!LoadShaderFromInventory(shader_dir, "vs", draw.vs_hash, &vs_dxbc,
                                     &shader_error) ||
            !LoadShaderFromInventory(shader_dir, "ps", draw.ps_hash, &ps_dxbc,
                                     &shader_error)) {
            result.outcome = "unsupported-shaders";
            result.error = shader_error;
            return result;
        }
        DxbcSpirvRequest vs_request;
        vs_request.dxbc = std::move(vs_dxbc);
        vs_request.profile = "vs_5_0";
        auto vs_translation = TranslateDxbcToSpirv(vs_request);
        result.backend_name = vs_translation.backend_name;
        result.backend_path = vs_translation.backend_path;
        result.backend_arguments = vs_translation.backend_arguments;
        if (!vs_translation.success) {
            result.outcome = "translation-failed";
            result.error = "external vertex shader translation failed (" +
                           vs_translation.outcome + ")";
            result.error_detail = vs_translation.error;
            return result;
        }
        DxbcSpirvRequest ps_request;
        ps_request.dxbc = std::move(ps_dxbc);
        ps_request.profile = "ps_5_0";
        auto ps_translation = TranslateDxbcToSpirv(ps_request);
        if (!ps_translation.success) {
            result.outcome = "translation-failed";
            result.error = "external pixel shader translation failed (" +
                           ps_translation.outcome + ")";
            result.error_detail = ps_translation.error;
            return result;
        }
        vs_spirv = std::move(vs_translation.spirv);
        ps_spirv = std::move(ps_translation.spirv);
    } else {
        vs_spirv.assign(vultra::shaders::unity_sprite_vert.begin(),
                        vultra::shaders::unity_sprite_vert.end());
        ps_spirv = control
                       ? std::vector<uint8_t>(
                             vultra::shaders::unity_sprite_control_frag.begin(),
                             vultra::shaders::unity_sprite_control_frag.end())
                       : std::vector<uint8_t>(
                             vultra::shaders::unity_sprite_frag.begin(),
                             vultra::shaders::unity_sprite_frag.end());
    }
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));

    CapturedDrawRenderResult render =
        RenderCapturedDrawVulkan(draw, vs_spirv, ps_spirv, validation,
                                 nullptr, 0, 0, false, 0, false, nullptr,
                                 external_backend || d3d9_external_layout,
                                 nullptr,
                                 nullptr, nullptr, nullptr, 0, 0, nullptr,
                                 gpu_index);
    if (tile_count > 1) {
        // Split-frame replay: each row band is rendered by a different GPU
        // (in parallel unless disabled) and the bands are composed into the
        // final image.
        CapturedDrawRenderResult composite;
        composite.pipeline_created = true;
        composite.render_ok = true;
        composite.validation_enabled = render.validation_enabled;
        composite.validation_note = render.validation_note;
        composite.depth_compare_ran = true;
        composite.depth_match = true;
        composite.stencil_compare_ran = true;
        composite.stencil_match = true;
        std::vector<uint8_t> composed(draw.after.size(), 0);
        std::vector<std::vector<uint8_t>> composed_targets(
            draw.targets.size(), std::vector<uint8_t>(draw.after.size(), 0));
        std::string gpu_names;
        std::vector<CapturedDrawRenderResult> tile_renders(tile_count);
        std::vector<int> tile_gpu_indices(tile_count);
        for (uint32_t tile = 0; tile < tile_count; ++tile) {
            tile_gpu_indices[tile] =
                tile_gpus.empty() ? gpu_index
                                  : tile_gpus[tile % tile_gpus.size()];
        }
        const auto render_tile = [&](uint32_t tile) {
            return RenderCapturedDrawVulkan(
                draw, vs_spirv, ps_spirv, validation, nullptr, 0, 0, false,
                0, false, nullptr, external_backend, nullptr, nullptr,
                nullptr, nullptr, 0, 0, nullptr, tile_gpu_indices[tile], tile,
                tile_count);
        };
        if (tile_parallel) {
            std::vector<std::future<CapturedDrawRenderResult>> futures;
            futures.reserve(tile_count);
            for (uint32_t tile = 0; tile < tile_count; ++tile) {
                futures.push_back(
                    std::async(std::launch::async,
                               [&render_tile, tile] { return render_tile(tile); }));
            }
            for (uint32_t tile = 0; tile < tile_count; ++tile) {
                tile_renders[tile] = futures[tile].get();
            }
        } else {
            for (uint32_t tile = 0; tile < tile_count; ++tile) {
                tile_renders[tile] = render_tile(tile);
            }
        }
        for (uint32_t tile = 0; tile < tile_count; ++tile) {
            const CapturedDrawRenderResult& tile_render = tile_renders[tile];
            composite.validation_error_count +=
                tile_render.validation_error_count;
            composite.denorm_fallback =
                composite.denorm_fallback || tile_render.denorm_fallback;
            composite.depth_match =
                composite.depth_match && tile_render.depth_match;
            composite.depth_mismatched_samples +=
                tile_render.depth_mismatched_samples;
            composite.depth_max_delta =
                (std::max)(composite.depth_max_delta, tile_render.depth_max_delta);
            composite.stencil_match =
                composite.stencil_match && tile_render.stencil_match;
            composite.stencil_mismatched_samples +=
                tile_render.stencil_mismatched_samples;
            if (tile == 0) {
                composite.depth_reference_checksum =
                    tile_render.depth_reference_checksum;
                composite.depth_rendered_checksum =
                    tile_render.depth_rendered_checksum;
            }
            if (!gpu_names.empty()) gpu_names += " + ";
            gpu_names += tile_render.gpu_name;
            if (!composite.render_ok) continue;
            if (!tile_render.render_ok ||
                tile_render.pixels.size() != draw.after.size()) {
                composite.render_ok = false;
                composite.error =
                    "tile " + std::to_string(tile) + ": " +
                    (tile_render.error.empty() ? "replay failed"
                                               : tile_render.error);
                continue;
            }
            composite.pipeline_created =
                composite.pipeline_created && tile_render.pipeline_created;
            const uint32_t y0 = static_cast<uint32_t>(
                static_cast<uint64_t>(draw.height) * tile / tile_count);
            const uint32_t y1 = static_cast<uint32_t>(
                static_cast<uint64_t>(draw.height) * (tile + 1) / tile_count);
            const size_t row_bytes = static_cast<size_t>(draw.width) * 4;
            std::memcpy(composed.data() + static_cast<size_t>(y0) * row_bytes,
                        tile_render.pixels.data() +
                            static_cast<size_t>(y0) * row_bytes,
                        static_cast<size_t>(y1 - y0) * row_bytes);
            for (size_t slot = 0; slot < draw.targets.size(); ++slot) {
                if (slot >= tile_render.target_pixels.size()) {
                    composite.render_ok = false;
                    composite.error =
                        "tile " + std::to_string(tile) +
                        ": missing render-target readback";
                    break;
                }
                std::memcpy(
                    composed_targets[slot].data() +
                        static_cast<size_t>(y0) * row_bytes,
                    tile_render.target_pixels[slot].data() +
                        static_cast<size_t>(y0) * row_bytes,
                    static_cast<size_t>(y1 - y0) * row_bytes);
            }
        }
        composite.gpu_name = gpu_names;
        composite.pixels = std::move(composed);
        composite.target_pixels = std::move(composed_targets);
        render = std::move(composite);
    }
    result.vulkan_gpu = render.gpu_name;
    result.validation_enabled = render.validation_enabled;
    result.validation_note = render.validation_note;
    result.validation_error_count =
        tile_count > 1 ? render.validation_error_count
                       : LiveRenderLastValidationErrorCount();
    result.denorm_fallback = render.denorm_fallback;
    result.pipeline_created = render.pipeline_created;
    result.render_ok = render.render_ok;
    result.reference_available = !draw.after.empty();
    result.rtv_changed = draw.before != draw.after;
    result.reference_checksum = HashBytes(draw.after);
    if (!render.error.empty()) result.error_detail = render.error;
    result.depth_compare_ran = render.depth_compare_ran;
    result.depth_match = render.depth_match;
    result.depth_mismatched_samples = render.depth_mismatched_samples;
    result.depth_max_delta = render.depth_max_delta;
    result.depth_reference_checksum = render.depth_reference_checksum;
    result.depth_rendered_checksum = render.depth_rendered_checksum;
    result.rendered_depth = render.depth_pixels;
    result.stencil_compare_ran = render.stencil_compare_ran;
    result.stencil_match = render.stencil_match;
    result.stencil_mismatched_samples = render.stencil_mismatched_samples;
    result.stencil_reference_checksum = render.stencil_reference_checksum;
    result.stencil_rendered_checksum = render.stencil_rendered_checksum;
    const size_t expected_rendered_bytes =
        draw.rtv_layers > 0 ? draw.after.size() / draw.rtv_layers
                           : draw.after.size();
    if (!render.render_ok || render.pixels.size() != expected_rendered_bytes) {
        result.outcome = "failed";
        result.error = render.error.empty() ? "Vulkan replay failed" : render.error;
        return result;
    }
    result.rendered_checksum = HashBytes(render.pixels);
    result.rendered_pixels = render.pixels;
    result.comparison_ran = true;
    CapturedDrawPixelComparison comparison;
    if (draw.rtv_layers > 1 && draw.after.size() % draw.rtv_layers == 0 &&
        render.pixels.size() == draw.after.size() / draw.rtv_layers) {
        // Layered target: without a geometry shader D3D writes only the first
        // slice of the RTV, so the replay must match slice 0 and leave the
        // remaining slices at their captured before content.
        const size_t layer_bytes = draw.after.size() / draw.rtv_layers;
        const auto layer_range = [layer_bytes](const std::vector<uint8_t>& bytes,
                                               uint32_t layer) {
            return std::vector<uint8_t>(
                bytes.begin() + static_cast<std::ptrdiff_t>(layer * layer_bytes),
                bytes.begin() + static_cast<std::ptrdiff_t>((layer + 1) * layer_bytes));
        };
        comparison = CompareCapturedDrawPixels(layer_range(draw.after, 0),
                                               render.pixels);
        for (uint32_t layer = 1; layer < draw.rtv_layers; ++layer) {
            const CapturedDrawPixelComparison untouched =
                CompareCapturedDrawPixels(layer_range(draw.before, layer),
                                          layer_range(draw.after, layer));
            comparison.exact = comparison.exact && untouched.exact;
            comparison.max_delta =
                (std::max)(comparison.max_delta, untouched.max_delta);
            comparison.mismatched_pixels += untouched.mismatched_pixels;
        }
    } else {
        comparison = CompareCapturedDrawPixels(draw.after, render.pixels);
    }
    if (draw.targets.size() > 1) {
        // Every render target is compared; slot 0/1 details are reported in
        // the mrt fields and the aggregate drives the outcome.
        comparison.max_delta = 0;
        comparison.mismatched_pixels = 0;
        comparison.exact = true;
        for (size_t slot = 0; slot < draw.targets.size(); ++slot) {
            const std::vector<uint8_t>& expected = draw.targets[slot].after;
            const std::vector<uint8_t> empty;
            const std::vector<uint8_t>& rendered =
                slot < render.target_pixels.size() ? render.target_pixels[slot]
                                                   : empty;
            const CapturedDrawPixelComparison slot_comparison =
                CompareCapturedDrawPixels(expected, rendered);
            comparison.max_delta =
                (std::max)(comparison.max_delta, slot_comparison.max_delta);
            comparison.mismatched_pixels += slot_comparison.mismatched_pixels;
            comparison.exact = comparison.exact && slot_comparison.exact;
            if (slot == 0) {
                result.mrt_match0 = slot_comparison.exact;
                result.mrt_mismatched0 = slot_comparison.mismatched_pixels;
                result.mrt_max_delta0 = slot_comparison.max_delta;
                result.mrt_reference0 = HashBytes(expected);
                result.mrt_rendered0 = HashBytes(rendered);
                result.mrt_rtv0_changed =
                    draw.targets[0].before != draw.targets[0].after;
            } else if (slot == 1) {
                result.mrt_match1 = slot_comparison.exact;
                result.mrt_mismatched1 = slot_comparison.mismatched_pixels;
                result.mrt_max_delta1 = slot_comparison.max_delta;
                result.mrt_reference1 = HashBytes(expected);
                result.mrt_rendered1 = HashBytes(rendered);
                result.mrt_rtv1_changed =
                    draw.targets[1].before != draw.targets[1].after;
            }
        }
        result.mrt_slot_count = static_cast<uint32_t>(draw.targets.size());
    }
    result.max_delta = comparison.max_delta;
    result.mismatched_pixels = comparison.mismatched_pixels;
    if (draw.width > 0 && draw.height > 0 && !draw.after.empty() &&
        render.pixels.size() == draw.after.size()) {
        const size_t groups_per_row = draw.after.size() / draw.height / 4;
        const size_t groups_per_pixel =
            groups_per_row == 0 ? 1 : (std::max)(size_t{1}, groups_per_row / draw.width);
        uint32_t min_x = 0xFFFFFFFFu;
        uint32_t min_y = 0xFFFFFFFFu;
        uint32_t max_x = 0;
        uint32_t max_y = 0;
        bool any = false;
        for (size_t group = 0; group < draw.after.size() / 4; ++group) {
            const size_t offset = group * 4;
            if (std::memcmp(render.pixels.data() + offset, draw.before.data() + offset,
                            4) != 0) {
                ++result.mismatched_before_samples;
            }
            if (std::memcmp(render.pixels.data() + offset, draw.after.data() + offset,
                            4) == 0) {
                continue;
            }
            const uint32_t x =
                static_cast<uint32_t>((group % groups_per_row) / groups_per_pixel);
            const uint32_t y = static_cast<uint32_t>(group / groups_per_row);
            min_x = (std::min)(min_x, x);
            min_y = (std::min)(min_y, y);
            max_x = (std::max)(max_x, x);
            max_y = (std::max)(max_y, y);
            any = true;
        }
        result.mismatch_box_valid = any;
        if (any) {
            result.mismatch_min_x = min_x;
            result.mismatch_min_y = min_y;
            result.mismatch_max_x = max_x;
            result.mismatch_max_y = max_y;
        }
    }
    if (draw.rtv_format == 10 &&
        render.pixels.size() == draw.after.size()) {
        float max_relative = 0.0f;
        float rgb_relative = 0.0f;
        float alpha_relative = 0.0f;
        bool within = true;
        for (size_t i = 0; i + 7 < draw.after.size(); i += 8) {
            for (int channel = 0; channel < 4; ++channel) {
                const float reference =
                    HalfToFloat(static_cast<uint16_t>(HalfAt(draw.after, i + channel * 2)));
                const float rendered = HalfToFloat(
                    static_cast<uint16_t>(HalfAt(render.pixels, i + channel * 2)));
                const float scale =
                    (std::max)(1.0f, (std::max)(std::fabs(reference), std::fabs(rendered)));
                const float relative_error =
                    std::fabs(reference - rendered) / scale;
                max_relative = (std::max)(max_relative, relative_error);
                if (channel == 3) {
                    alpha_relative = (std::max)(alpha_relative, relative_error);
                } else {
                    rgb_relative = (std::max)(rgb_relative, relative_error);
                }
                if (relative_error > 1e-3f) within = false;
            }
        }
        result.float_comparison_ran = true;
        result.float_max_relative_error = max_relative;
        result.float_rgb_max_relative_error = rgb_relative;
        result.float_alpha_max_relative_error = alpha_relative;
        result.float_tolerance_match = within;
    }
    result.pixels_match = comparison.exact;
    if (!comparison.exact && result.error_detail.empty() &&
        draw.before == draw.after) {
        // The reference proves the draw changed nothing; a replay that writes
        // pixels differs in a shader branch, discard or sampled mip.
        result.error_detail =
            "the captured draw left its target unchanged but the replay wrote pixels";
    }
    result.edge_tolerance = edge_tolerance;
    result.interpolation_tolerance = interpolation_tolerance;
    if ((edge_tolerance || interpolation_tolerance) && !comparison.exact &&
        render.pixels.size() == draw.after.size() && draw.width > 0 &&
        draw.height > 0) {
        // Accept the mismatch only when it is a pure coverage difference: the
        // reference pixel still holds the captured before value (the draw did
        // not cover it there) while the replayed pixel changed it, and the
        // replayed pixel sits on a rendered-color edge. Wrong colors or a
        // shifted image are rejected.
        const auto same_rendered = [&](size_t a, size_t b) {
            return std::memcmp(render.pixels.data() + a,
                               render.pixels.data() + b, 4) == 0;
        };
        const auto same_before = [&](size_t index) {
            return index + 3 < draw.before.size() &&
                   std::memcmp(draw.after.data() + index,
                               draw.before.data() + index, 4) == 0;
        };
        const auto changed_from_before = [&](size_t index) {
            return index + 3 < draw.before.size() &&
                   std::memcmp(render.pixels.data() + index,
                               draw.before.data() + index, 4) != 0;
        };
        uint32_t tolerated = 0;
        bool all_edge = true;
        for (size_t index = 0; index + 3 < render.pixels.size(); index += 4) {
            if (std::memcmp(render.pixels.data() + index,
                            draw.after.data() + index, 4) == 0) {
                continue;
            }
            const bool coverage_tie =
                same_before(index) && changed_from_before(index);
            const uint32_t pixel = static_cast<uint32_t>(index / 4);
            const uint32_t x = pixel % draw.width;
            const uint32_t y = pixel / draw.width;
            bool interpolation_tie = false;
            if (interpolation_tolerance) {
                // A tie needs both colors adjacent to the pixel: the reference
                // color somewhere in the rendered neighborhood and the
                // rendered color somewhere in the reference neighborhood.
                const auto neighbor_has = [&](const std::vector<uint8_t>& image,
                                              size_t origin,
                                              const uint8_t* color) {
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0) continue;
                            const int nx = static_cast<int>(x) + dx;
                            const int ny = static_cast<int>(y) + dy;
                            if (nx < 0 || ny < 0 ||
                                nx >= static_cast<int>(draw.width) ||
                                ny >= static_cast<int>(draw.height)) {
                                continue;
                            }
                            const size_t neighbor =
                                (static_cast<size_t>(ny) * draw.width +
                                 static_cast<size_t>(nx)) * 4;
                            if (std::memcmp(image.data() + neighbor, color, 4) == 0) {
                                return true;
                            }
                        }
                    }
                    (void)origin;
                    return false;
                };
                interpolation_tie =
                    neighbor_has(render.pixels, index, draw.after.data() + index) &&
                    neighbor_has(draw.after, index, render.pixels.data() + index);
            }
            if (!coverage_tie && !interpolation_tie) {
                all_edge = false;
                break;
            }
            bool edge = false;
            for (int dy = -1; dy <= 1 && !edge; ++dy) {
                for (int dx = -1; dx <= 1 && !edge; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const int nx = static_cast<int>(x) + dx;
                    const int ny = static_cast<int>(y) + dy;
                    if (nx < 0 || ny < 0 || nx >= static_cast<int>(draw.width) ||
                        ny >= static_cast<int>(draw.height)) {
                        continue;
                    }
                    if (!same_rendered(index,
                                       (static_cast<size_t>(ny) * draw.width +
                                        static_cast<size_t>(nx)) * 4)) {
                        edge = true;
                    }
                }
            }
            if (coverage_tie && !edge) {
                all_edge = false;
                break;
            }
            ++tolerated;
        }
        if (all_edge && tolerated > 0 &&
            tolerated == comparison.mismatched_pixels) {
            result.edge_tolerance_accepted = true;
            result.tolerated_pixels = tolerated;
        }
    }
    const bool any_control = control || perturb_texture || perturb_ubo;
    result.validation_clean =
        !validation ||
        (result.validation_enabled && result.validation_error_count == 0);
    result.control_detected = control && !comparison.exact;
    result.negative_control_detected = any_control && !comparison.exact;
    result.perturbation_detected = perturb_texture && !comparison.exact;
    result.ubo_perturbation_detected = perturb_ubo && !comparison.exact;
    if (any_control) {
        if (control) {
            result.outcome = result.control_detected ? "control-detected" : "control-failed";
        } else if (perturb_texture) {
            result.outcome = result.perturbation_detected ? "perturbation-detected"
                                                          : "perturbation-failed";
        } else {
            result.outcome = result.ubo_perturbation_detected ? "ubo-perturbation-detected"
                                                              : "ubo-perturbation-failed";
        }
        const bool detected = control ? result.control_detected
                                      : perturb_texture ? result.perturbation_detected
                                                        : result.ubo_perturbation_detected;
        result.success = result.pipeline_created && result.render_ok && result.comparison_ran &&
                         detected && result.validation_clean;
    } else {
        const bool depth_clean = !result.depth_compare_ran || result.depth_match;
        const bool stencil_clean =
            !result.stencil_compare_ran || result.stencil_match;
        const bool pixels_ok =
            result.pixels_match || result.edge_tolerance_accepted;
        result.outcome =
            (pixels_ok && result.validation_clean && depth_clean && stencil_clean)
                ? (result.edge_tolerance_accepted
                       ? "game-draw-replayed-tolerated"
                       : "game-draw-replayed")
                : "failed";
        result.success = result.pipeline_created && result.render_ok && result.comparison_ran &&
                         pixels_ok && result.validation_clean && depth_clean &&
                         stencil_clean;
        if (result.pixels_match && result.validation_clean && !depth_clean &&
            result.error.empty()) {
            result.error = "replayed depth does not match the captured depth";
        }
        if (result.pixels_match && result.validation_clean && !stencil_clean &&
            result.error.empty()) {
            result.error = "replayed stencil does not match the captured stencil";
        }
    }
    if (external_backend) {
        result.note =
            "Prototype real-game D3D11 draw replay using the external DXBC-to-SPIR-V backend. "
            "The staged proxy captured the draw's vertex/index buffers, input layout, constant "
            "buffers (VS CB0-CB3 and PS CB0), SRV texture slots, sampler, blend/raster/depth "
            "state and the render target before and after the draw. The captured VS/PS DXBC "
            "are translated externally; VS CB0-CB3 are vertex UBOs, PS CB0 is fragment UBO 0, "
            "and pixel-stage samplers/images use descriptor set 1. Captured single-sample "
            "D32_FLOAT_S8X24 depth is uploaded and tested with the captured comparison; "
            "stencil is only accepted when it is an ALWAYS/KEEP no-op. A8_UNORM textures are "
            "expanded to RGBA8 (0,0,0,A). Every sampler binding reuses captured sampler slot 0 "
            "because only that slot is captured. Vulkan starts from the captured RTV-before, "
            "replays the indexed draw, and compares the result byte-for-byte with the captured "
            "RTV-after. A reported 32-bit denorm fix-up may be applied. The captured DXBC is "
            "external and is not embedded or redistributed. One title's draw range, not "
            "general game compatibility.";
    } else {
        result.note =
            "Prototype real-game D3D11 draw replay. The staged proxy captured the draw's vertex and "
            "index buffers, input layout, constant buffers, SRV texture, sampler, blend/raster state "
            "and the D3D11 render target before and after the draw. unity_sprite.vert/frag are the "
            "hand-written Vulkan translations of the captured Unity VS/PS. Vulkan starts from the "
            "captured RTV-before, replays the indexed draw with the captured state, and compares the "
            "result byte-for-byte with the captured RTV-after. The captured DXBC is external and is "
            "not embedded or redistributed. This is one draw from one game, not general game "
            "compatibility; depth-enabled draws, multiple render targets and un-captured resource "
            "types are out of scope.";
    }
    if (!result.rtv_changed) {
        result.note +=
            " The captured RTV is unchanged by this draw, so the exact match validates the "
            "replay path but does not demonstrate a visible scene draw.";
    }
    if (tile_count > 1) {
        result.note +=
            " Split-frame replay: " + std::to_string(tile_count) +
            " row bands were rendered across " + render.gpu_name +
            " and composed; only each tile's depth rows are compared.";
    }
    if (external_backend && draw.legacy_sampler_slot0) {
        result.note +=
            " The capture records only PS sampler slot 0, so every sampler "
            "register reuses it.";
    }
    if (control) {
        result.note += " Negative control: the pixel shader deliberately writes magenta; a "
                       "nonzero delta against the captured RTV is the expected result.";
    }
    if (perturb_texture) {
        result.note += " Resource-use control: the captured texture is replaced with magenta "
                       "while the translated pixel shader is kept; a nonzero delta proves the "
                       "main shader samples the captured texture.";
    }
    if (perturb_ubo) {
        result.note += " Resource-use control: the captured CB2[17].x matrix element is halved "
                       "while the translated shaders are kept; a nonzero delta proves the main "
                       "vertex shader uses the captured constant buffer.";
    }
    if (!result.success && result.error.empty()) {
        result.error = any_control
                           ? "negative control did not change the captured output"
                           : result.mismatched_pixels != 0
                                 ? "Vulkan replay did not match the captured D3D11 RTV"
                                 : "captured draw replay failed";
    }
    return result;
}

bool LiveRenderLastValidationEnabled() {
    return g_last_validation_enabled.load() == 1;
}

const char* LiveRenderLastGpuName() {
    return g_last_gpu_name.c_str();
}

uint32_t LiveRenderLastValidationErrorCount() {
    return g_last_validation_error_count.load();
}

const char* LiveRenderLastTranslator() {
    return g_last_live_translator.c_str();
}

const char* LiveRenderLastBackendPath() {
    return g_last_live_backend_path.c_str();
}

bool LiveRenderLastDenormFallback() {
    return g_last_denorm_fallback.load();
}

CapturedDrawReplayResult RunCapturedColorDrawReplay(const std::string& capture_dir,
                                                    bool validation, bool control,
                                                    int gpu_index) {
    CapturedDrawReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "game-color-draw-replay";
    result.validation_requested = validation;
    result.control = control;
    CapturedColorDraw draw;
    std::string error;
    if (!LoadCapturedColorDraw(capture_dir, &draw, &error)) {
        result.outcome = "unsupported-capture";
        result.error = error;
        return result;
    }
    result.draw_index = draw.draw_index;
    result.draw_type = "DrawIndexed";
    result.index_count = draw.index_count;
    result.width = draw.width;
    result.height = draw.height;
    result.rtv_samples = draw.rtv_samples;
    bool srgb = false;
    const VkFormat format = ToVkFormat(draw.rtv_format, &srgb);
    result.format = format == VK_FORMAT_R8G8B8A8_SRGB ? "R8G8B8A8_UNORM_SRGB"
                                                       : "R8G8B8A8_UNORM";
    result.vs_dxbc_hash = draw.vs_hash;
    result.ps_dxbc_hash = draw.ps_hash;
    if (draw.vs_hash != "0xc20a3a62817c1aa5" ||
        draw.ps_hash != "0x6da054399edfdc49") {
        result.outcome = "unsupported-shaders";
        result.error = "captured VS/PS hashes do not match the Aperture color pair";
        return result;
    }
    if (format == VK_FORMAT_UNDEFINED) {
        result.outcome = "unsupported-capture";
        result.error = "captured RTV format is not supported";
        return result;
    }
    vk::Loader loader;
    if (!loader.Initialize(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, &error);
    if (!instance) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_error_count = instance->validation_error_count();
    result.validation_note = std::string(instance->validation_note());
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = SelectReplayGpu(gpus, gpu_index, &error);
    if (selected == nullptr) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.vulkan_gpu = selected->name;
    auto device = vk::Device::Create(loader, *selected, validation, &error);
    if (!device) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();
    const std::vector<uint8_t> vs_spirv(vultra::shaders::game_color_vert.begin(),
                                        vultra::shaders::game_color_vert.end());
    const std::vector<uint8_t> ps_spirv =
        control ? std::vector<uint8_t>(vultra::shaders::unity_sprite_control_frag.begin(),
                                       vultra::shaders::unity_sprite_control_frag.end())
                : std::vector<uint8_t>(vultra::shaders::game_color_frag.begin(),
                                       vultra::shaders::game_color_frag.end());
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));
    VkShaderModule vs = device->CreateShaderModule(vs_spirv.data(), vs_spirv.size(), &error);
    VkShaderModule ps = device->CreateShaderModule(ps_spirv.data(), ps_spirv.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "color shader module creation failed" : error;
        if (vs) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps) fn.vkDestroyShaderModule(handle, ps, nullptr);
        return result;
    }
    auto color_image = device->CreateImage2D(
        draw.width, draw.height, format,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    auto color_upload = device->CreateBuffer(
        draw.before.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    auto readback = device->CreateBuffer(
        draw.after.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    auto vertex_buffer = device->CreateBuffer(
        draw.vertex_data.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    auto index_buffer = device->CreateBuffer(
        draw.index_data.size(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const auto cleanup = [&]() {
        if (pipeline) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (pipeline_layout) fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        if (framebuffer) fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        if (render_pass) fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        device->DestroyImage(color_image);
        device->DestroyBuffer(color_upload);
        device->DestroyBuffer(readback);
        device->DestroyBuffer(vertex_buffer);
        device->DestroyBuffer(index_buffer);
        fn.vkDestroyShaderModule(handle, vs, nullptr);
        fn.vkDestroyShaderModule(handle, ps, nullptr);
    };
    if (!color_image.image || !color_upload.buffer || !readback.buffer ||
        !vertex_buffer.buffer || !index_buffer.buffer) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "color replay resource creation failed" : error;
        cleanup();
        return result;
    }
    std::memcpy(color_upload.mapped, draw.before.data(), draw.before.size());
    std::memcpy(vertex_buffer.mapped, draw.vertex_data.data(), draw.vertex_data.size());
    std::memcpy(index_buffer.mapped, draw.index_data.data(), draw.index_data.size());

    VkAttachmentDescription attachment{};
    attachment.format = format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference color_reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_reference;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = 1;
    render_pass_info.pAttachments = &attachment;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    if (fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateRenderPass failed";
        cleanup();
        return result;
    }
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &color_image.view;
    framebuffer_info.width = draw.width;
    framebuffer_info.height = draw.height;
    framebuffer_info.layers = 1;
    if (fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateFramebuffer failed";
        cleanup();
        return result;
    }
    VkPipelineLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (fn.vkCreatePipelineLayout(handle, &layout_info, nullptr, &pipeline_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreatePipelineLayout failed";
        cleanup();
        return result;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    VkVertexInputBindingDescription vertex_binding{0, draw.stride,
                                                   VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 2> attributes{};
    for (size_t i = 0; i < draw.attributes.size(); ++i) {
        VkFormat attribute_format = VK_FORMAT_UNDEFINED;
        if (!ToVkVertexFormat(draw.attributes[i].format, draw.attributes[i].location,
                              &attribute_format)) {
            result.outcome = "unsupported-capture";
            result.error = "captured vertex format is not supported";
            cleanup();
            return result;
        }
        attributes[i] = {draw.attributes[i].location, 0, attribute_format,
                         draw.attributes[i].offset};
    }
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &vertex_binding;
    vertex_input.vertexAttributeDescriptionCount = 2;
    vertex_input.pVertexAttributeDescriptions = attributes.data();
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
    rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_FALSE;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = 1;
    color_blend.pAttachments = &blend;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                             VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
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
    if (fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info, nullptr,
                                     &pipeline) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateGraphicsPipelines failed";
        cleanup();
        return result;
    }
    result.pipeline_created = true;
    VkCommandBuffer command = device->AllocateCommandBuffer(&error);
    VkFence fence = command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
    if (!command || !fence) {
        if (command) device->FreeCommandBuffer(command);
        if (fence) fn.vkDestroyFence(handle, fence, nullptr);
        result.outcome = "setup-failed";
        result.error = error.empty() ? "command buffer/fence creation failed" : error;
        cleanup();
        return result;
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.image = color_image.image;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                            1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {draw.width, draw.height, 1};
    fn.vkCmdCopyBufferToImage(command, color_upload.buffer, color_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr,
                            0, nullptr, 1, &barrier);
    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {draw.width, draw.height};
    fn.vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDeviceSize vertex_offset = 0;
    fn.vkCmdBindVertexBuffers(command, 0, 1, &vertex_buffer.buffer, &vertex_offset);
    fn.vkCmdBindIndexBuffer(command, index_buffer.buffer, 0, VK_INDEX_TYPE_UINT16);
    VkViewport viewport{draw.viewport_x, draw.viewport_y + draw.viewport_height,
                        draw.viewport_width, -draw.viewport_height, 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {draw.width, draw.height}};
    fn.vkCmdSetViewport(command, 0, 1, &viewport);
    fn.vkCmdSetScissor(command, 0, 1, &scissor);
    fn.vkCmdDrawIndexed(command, draw.index_count, 1, draw.start_index, draw.base_vertex, 0);
    fn.vkCmdEndRenderPass(command);
    VkMemoryBarrier to_transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_transfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_transfer, 0,
                            nullptr, 0, nullptr);
    fn.vkCmdCopyImageToBuffer(command, color_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1,
                              &copy);
    fn.vkEndCommandBuffer(command);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    if (submit_result != VK_SUCCESS ||
        fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        result.outcome = "failed";
        result.error = "color replay submit/wait failed";
        cleanup();
        return result;
    }
    result.render_ok = true;
    result.validation_error_count = instance->validation_error_count();
    result.reference_available = true;
    result.rtv_changed = draw.before != draw.after;
    result.comparison_ran = true;
    result.reference_checksum = HashBytes(draw.after);
    const std::vector<uint8_t> rendered(
        static_cast<const uint8_t*>(readback.mapped),
        static_cast<const uint8_t*>(readback.mapped) + draw.after.size());
    result.rendered_checksum = HashBytes(rendered);
    result.rendered_pixels = rendered;
    const CapturedDrawPixelComparison comparison =
        CompareCapturedDrawPixels(draw.after, rendered);
    result.max_delta = comparison.max_delta;
    result.mismatched_pixels = comparison.mismatched_pixels;
    result.pixels_match = comparison.exact;
    result.control_detected = control && !comparison.exact;
    result.negative_control_detected = control && !comparison.exact;
    if (control) {
        result.success = result.pipeline_created && result.render_ok &&
                         result.comparison_ran && result.control_detected;
        result.outcome = result.success ? "control-detected" : "control-failed";
        if (!result.success) {
            result.error = "negative control did not change the captured output";
        }
    } else {
        result.success = result.pipeline_created && result.render_ok && result.pixels_match;
        result.outcome = result.success ? "game-color-draw-replayed" : "failed";
        if (!result.success) {
            result.error = "color draw replay did not match the captured RTV";
        }
    }
    result.note =
        "POSITION/COLOR DrawIndexed replay. The captured vs_4_0/ps_4_0 DXBC were "
        "disassembled and hand-translated instruction-for-instruction: the vertex shader "
        "passes POSITION through as SV_POSITION with w=1 and COLOR through, and the pixel "
        "shader writes COLOR. This Aperture Desk Job capture targets a 4x MSAA RTV; the "
        "proxy resolved it before capture, so this validates the resolved RTV exactly, not "
        "per-sample Vulkan rasterization. One draw only; cull/blend/depth variants outside "
        "this capture are rejected.";
    if (!result.rtv_changed) {
        result.note +=
            " The captured resolved RTV is unchanged by this draw (transparent fullscreen "
            "quad); the exact match validates the MSAA resolved-RTV replay path but does "
            "not demonstrate a visible scene draw.";
    }
    if (control) {
        result.note +=
            " Negative control: the pixel shader deliberately writes magenta; a nonzero "
            "delta against the captured RTV is the expected result.";
    }
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    cleanup();
    return result;
}

CapturedDrawReplayResult RunCapturedApertureSpriteReplay(
    const std::string& capture_dir, bool validation, bool control, int gpu_index,
    uint64_t adapter_luid, bool has_adapter_luid) {
    CapturedDrawReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "game-aperture-sprite-replay";
    result.validation_requested = validation;
    result.control = control;

    CapturedApertureSpriteDraw draw;
    std::string error;
    if (!LoadCapturedApertureSpriteDraw(capture_dir, &draw, &error)) {
        result.outcome = "unsupported-capture";
        result.error = error;
        return result;
    }
    result.draw_index = draw.draw_index;
    result.draw_type = "DrawIndexed";
    result.index_count = draw.index_count;
    result.width = draw.width;
    result.height = draw.height;
    result.rtv_samples = draw.rtv_samples;
    result.format = "R8G8B8A8_UNORM_SRGB";
    result.vs_dxbc_hash = draw.vs_hash;
    result.ps_dxbc_hash = draw.ps_hash;
    if (draw.vs_hash != "0x6fcd67ae46a8a71f" ||
        draw.ps_hash != "0x919ce09b6e36b718") {
        result.outcome = "unsupported-shaders";
        result.error = "captured VS/PS hashes do not match the Aperture sprite pair";
        return result;
    }

    const std::vector<uint8_t> vs_spirv(vultra::shaders::aperture_sprite_vert.begin(),
                                        vultra::shaders::aperture_sprite_vert.end());
    const std::vector<uint8_t> ps_spirv =
        control ? std::vector<uint8_t>(vultra::shaders::unity_sprite_control_frag.begin(),
                                       vultra::shaders::unity_sprite_control_frag.end())
                : std::vector<uint8_t>(vultra::shaders::aperture_sprite_frag.begin(),
                                       vultra::shaders::aperture_sprite_frag.end());
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));

    vk::Loader loader;
    if (!loader.Initialize(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, &error);
    if (!instance) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_messenger_active = instance->debug_messenger_active();
    result.validation_error_count = instance->validation_error_count();
    result.validation_note = std::string(instance->validation_note());
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = nullptr;
    if (has_adapter_luid) {
        for (const auto& gpu : gpus) {
            if (!gpu.has_device_luid || gpu.device_luid != adapter_luid) {
                continue;
            }
            if (gpu.usable_for_benchmark()) {
                selected = &gpu;
                break;
            }
        }
        if (selected == nullptr) {
            result.outcome = "setup-failed";
            result.error =
                "no usable Vulkan GPU matches the D3D11 adapter LUID";
            return result;
        }
    } else {
        selected = SelectReplayGpu(gpus, gpu_index, &error);
    }
    if (selected == nullptr) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.vulkan_gpu = selected->name;
    auto device = vk::Device::Create(loader, *selected, validation, &error);
    if (!device) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();

    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule ps = VK_NULL_HANDLE;
    vk::ImageAllocation color_image;
    vk::ImageAllocation texture_image;
    vk::BufferAllocation color_upload;
    vk::BufferAllocation texture_upload;
    vk::BufferAllocation readback;
    vk::BufferAllocation vertex_buffer;
    vk::BufferAllocation index_buffer;
    vk::BufferAllocation constant_buffer;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptor_layout = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    const auto cleanup = [&]() {
        if (pipeline != VK_NULL_HANDLE) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (framebuffer != VK_NULL_HANDLE) {
            fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        }
        if (render_pass != VK_NULL_HANDLE) {
            fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        }
        if (pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        }
        if (descriptor_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, descriptor_pool, nullptr);
        }
        if (descriptor_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, descriptor_layout, nullptr);
        }
        if (sampler != VK_NULL_HANDLE) fn.vkDestroySampler(handle, sampler, nullptr);
        device->DestroyImage(color_image);
        device->DestroyImage(texture_image);
        device->DestroyBuffer(color_upload);
        device->DestroyBuffer(texture_upload);
        device->DestroyBuffer(readback);
        device->DestroyBuffer(vertex_buffer);
        device->DestroyBuffer(index_buffer);
        device->DestroyBuffer(constant_buffer);
        if (vs != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, ps, nullptr);
    };

    vs = device->CreateShaderModule(vs_spirv.data(), vs_spirv.size(), &error);
    ps = device->CreateShaderModule(ps_spirv.data(), ps_spirv.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "Aperture sprite shader module creation failed" : error;
        cleanup();
        return result;
    }

    color_image = device->CreateImage2D(
        draw.width, draw.height, VK_FORMAT_R8G8B8A8_SRGB,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    texture_image = device->CreateImage2D(
        draw.texture_width, draw.texture_height, VK_FORMAT_BC1_RGBA_SRGB_BLOCK,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error, true, draw.texture_mips);
    color_upload = device->CreateBuffer(
        draw.before.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    texture_upload = device->CreateBuffer(
        draw.texture_chain.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    readback = device->CreateBuffer(
        draw.after.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    vertex_buffer = device->CreateBuffer(
        draw.vertex_data.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    index_buffer = device->CreateBuffer(
        draw.index_data.size(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    constant_buffer = device->CreateBuffer(
        draw.ps_cb.size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    if (!color_image.image || !texture_image.image || !color_upload.buffer ||
        !texture_upload.buffer || !readback.buffer || !vertex_buffer.buffer ||
        !index_buffer.buffer || !constant_buffer.buffer) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "Aperture sprite resource creation failed" : error;
        cleanup();
        return result;
    }
    std::memcpy(color_upload.mapped, draw.before.data(), draw.before.size());
    std::memcpy(texture_upload.mapped, draw.texture_chain.data(),
                draw.texture_chain.size());
    std::memcpy(vertex_buffer.mapped, draw.vertex_data.data(), draw.vertex_data.size());
    std::memcpy(index_buffer.mapped, draw.index_data.data(), draw.index_data.size());
    std::memcpy(constant_buffer.mapped, draw.ps_cb.data(), draw.ps_cb.size());

    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter = VK_FILTER_LINEAR;
    sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_info.addressModeU = ToVkAddress(draw.address_u);
    sampler_info.addressModeV = ToVkAddress(draw.address_v);
    sampler_info.addressModeW = ToVkAddress(draw.address_w);
    sampler_info.minLod = 0.0f;
    sampler_info.maxLod = static_cast<float>(draw.texture_mips - 1);
    if (fn.vkCreateSampler(handle, &sampler_info, nullptr, &sampler) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateSampler failed";
        cleanup();
        return result;
    }

    VkDescriptorSetLayoutBinding bindings[2] = {};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout_info.bindingCount = 2;
    layout_info.pBindings = bindings;
    if (fn.vkCreateDescriptorSetLayout(handle, &layout_info, nullptr, &descriptor_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorSetLayout failed";
        cleanup();
        return result;
    }
    VkDescriptorPoolSize pool_sizes[2] = {};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_sizes[0].descriptorCount = 1;
    pool_sizes[1].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    pool_sizes[1].descriptorCount = 1;
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 1;
    pool_info.poolSizeCount = 2;
    pool_info.pPoolSizes = pool_sizes;
    if (fn.vkCreateDescriptorPool(handle, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorPool failed";
        cleanup();
        return result;
    }
    VkDescriptorSetAllocateInfo allocate_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate_info.descriptorPool = descriptor_pool;
    allocate_info.descriptorSetCount = 1;
    allocate_info.pSetLayouts = &descriptor_layout;
    if (fn.vkAllocateDescriptorSets(handle, &allocate_info, &descriptor_set) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkAllocateDescriptorSets failed";
        cleanup();
        return result;
    }
    VkDescriptorImageInfo image_info{};
    image_info.sampler = sampler;
    image_info.imageView = texture_image.view;
    image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkDescriptorBufferInfo buffer_info{constant_buffer.buffer, 0, draw.ps_cb.size()};
    VkWriteDescriptorSet writes[2] = {};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = descriptor_set;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &image_info;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = descriptor_set;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[1].pBufferInfo = &buffer_info;
    fn.vkUpdateDescriptorSets(handle, 2, writes, 0, nullptr);

    VkPipelineLayoutCreateInfo pipeline_layout_info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &descriptor_layout;
    if (fn.vkCreatePipelineLayout(handle, &pipeline_layout_info, nullptr, &pipeline_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreatePipelineLayout failed";
        cleanup();
        return result;
    }

    VkAttachmentDescription attachment{};
    attachment.format = VK_FORMAT_R8G8B8A8_SRGB;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference color_reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_reference;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = 1;
    render_pass_info.pAttachments = &attachment;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    if (fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateRenderPass failed";
        cleanup();
        return result;
    }
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &color_image.view;
    framebuffer_info.width = draw.width;
    framebuffer_info.height = draw.height;
    framebuffer_info.layers = 1;
    if (fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateFramebuffer failed";
        cleanup();
        return result;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    VkVertexInputBindingDescription vertex_binding{0, draw.stride,
                                                   VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 3> attributes{};
    for (size_t i = 0; i < draw.attributes.size(); ++i) {
        VkFormat attribute_format = VK_FORMAT_UNDEFINED;
        if (!ToVkVertexFormat(draw.attributes[i].format, draw.attributes[i].location,
                              &attribute_format)) {
            result.outcome = "unsupported-capture";
            result.error = "captured vertex format is not supported";
            cleanup();
            return result;
        }
        attributes[i] = {draw.attributes[i].location, 0, attribute_format,
                         draw.attributes[i].offset};
    }
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &vertex_binding;
    vertex_input.vertexAttributeDescriptionCount = 3;
    vertex_input.pVertexAttributeDescriptions = attributes.data();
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
    rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = ToVkBlend(draw.src_blend);
    blend.dstColorBlendFactor = ToVkBlend(draw.dest_blend);
    blend.colorBlendOp = ToVkBlendOp(draw.blend_op);
    blend.srcAlphaBlendFactor = ToVkBlend(draw.src_blend_alpha);
    blend.dstAlphaBlendFactor = ToVkBlend(draw.dest_blend_alpha);
    blend.alphaBlendOp = ToVkBlendOp(draw.blend_op_alpha);
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT;
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = 1;
    color_blend.pAttachments = &blend;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                             VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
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
    if (fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info, nullptr,
                                     &pipeline) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateGraphicsPipelines failed";
        cleanup();
        return result;
    }
    result.pipeline_created = true;

    VkCommandBuffer command = device->AllocateCommandBuffer(&error);
    VkFence fence = command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
    if (!command || !fence) {
        if (command) device->FreeCommandBuffer(command);
        if (fence) fn.vkDestroyFence(handle, fence, nullptr);
        result.outcome = "setup-failed";
        result.error = error.empty() ? "command buffer/fence creation failed" : error;
        cleanup();
        return result;
    }

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.image = color_image.image;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {draw.width, draw.height, 1};
    fn.vkCmdCopyBufferToImage(command, color_upload.buffer, color_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);

    barrier.image = texture_image.image;
    barrier.subresourceRange.levelCount = draw.texture_mips;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkDeviceSize texture_offset = 0;
    for (uint32_t mip = 0; mip < draw.texture_mips; ++mip) {
        const uint32_t mip_width = (std::max)(1u, draw.texture_width >> mip);
        const uint32_t mip_height = (std::max)(1u, draw.texture_height >> mip);
        VkBufferImageCopy mip_copy{};
        mip_copy.bufferOffset = texture_offset;
        mip_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        mip_copy.imageSubresource.mipLevel = mip;
        mip_copy.imageSubresource.layerCount = 1;
        mip_copy.imageExtent = {mip_width, mip_height, 1};
        fn.vkCmdCopyBufferToImage(command, texture_upload.buffer, texture_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &mip_copy);
        texture_offset += Bc1MipSize(mip_width, mip_height);
    }
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                            1, &barrier);

    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {draw.width, draw.height};
    fn.vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0,
                               1, &descriptor_set, 0, nullptr);
    const VkDeviceSize vertex_offset = 0;
    fn.vkCmdBindVertexBuffers(command, 0, 1, &vertex_buffer.buffer, &vertex_offset);
    fn.vkCmdBindIndexBuffer(command, index_buffer.buffer, 0, VK_INDEX_TYPE_UINT16);
    VkViewport viewport{draw.viewport_x, draw.viewport_y + draw.viewport_height,
                        draw.viewport_width, -draw.viewport_height, 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {draw.width, draw.height}};
    fn.vkCmdSetViewport(command, 0, 1, &viewport);
    fn.vkCmdSetScissor(command, 0, 1, &scissor);
    fn.vkCmdDrawIndexed(command, draw.index_count, 1, draw.start_index, draw.base_vertex, 0);
    fn.vkCmdEndRenderPass(command);
    VkMemoryBarrier to_transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_transfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_transfer, 0, nullptr,
                            0, nullptr);
    fn.vkCmdCopyImageToBuffer(command, color_image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              readback.buffer, 1, &copy);
    fn.vkEndCommandBuffer(command);

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    if (submit_result != VK_SUCCESS ||
        fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        result.outcome = "failed";
        result.error = "Aperture sprite submit/wait failed";
        cleanup();
        return result;
    }
    result.render_ok = true;
    result.validation_error_count = instance->validation_error_count();
    result.validation_clean =
        !validation ||
        (result.validation_enabled && result.validation_messenger_active &&
         result.validation_error_count == 0);
    result.reference_available = true;
    result.rtv_changed = draw.before != draw.after;
    result.comparison_ran = true;
    result.reference_checksum = HashBytes(draw.after);
    const std::vector<uint8_t> rendered(
        static_cast<const uint8_t*>(readback.mapped),
        static_cast<const uint8_t*>(readback.mapped) + draw.after.size());
    result.rendered_checksum = HashBytes(rendered);
    result.rendered_pixels = rendered;
    const CapturedDrawPixelComparison comparison =
        CompareCapturedDrawPixels(draw.after, rendered);
    result.max_delta = comparison.max_delta;
    result.mismatched_pixels = comparison.mismatched_pixels;
    result.pixels_match = comparison.exact;
    result.control_detected = control && !comparison.exact;
    result.negative_control_detected = control && !comparison.exact;
    if (control) {
        result.success = result.pipeline_created && result.render_ok &&
                         result.comparison_ran && result.control_detected &&
                         result.validation_clean;
        result.outcome = result.success ? "control-detected" : "control-failed";
        if (!result.success) {
            result.error = "Aperture sprite negative control did not change the output";
        }
    } else {
        result.success = result.pipeline_created && result.render_ok &&
                         result.pixels_match && result.validation_clean;
        result.outcome = result.success ? "game-aperture-sprite-replayed" : "failed";
        if (!result.success) {
            result.error = "Aperture sprite replay did not match the captured RTV";
        }
    }
    if (!result.validation_clean) {
        result.outcome = "validation-failed";
        result.error =
            !result.validation_enabled
                ? "Vulkan validation was requested but not enabled"
                : (!result.validation_messenger_active
                       ? "Vulkan validation messenger is not active"
                       : "Vulkan validation reported errors in the Aperture sprite replay");
    }
    result.note =
        "Aperture Desk Job BC1 sRGB sprite replay. The captured vs_4_0/ps_4_0 DXBC "
        "were disassembled and hand-translated in aperture_sprite.vert/frag: position "
        "Y is flipped, color/UV pass through, PS samples the BC1 sRGB texture, applies "
        "the captured CB0 aspect arithmetic, multiplies by vertex color, and blends with "
        "SRC_ALPHA/INV_SRC_ALPHA writing RGB. The full captured mip chain and PS CB0 are "
        "uploaded; the proxy resolved the 4x MSAA target before capture, so this validates "
        "the resolved RTV, not per-sample rasterization. One draw only.";
    if (control) {
        result.note +=
            " Negative control: a magenta pixel shader replaces the captured PS; a nonzero "
            "delta is expected.";
    }
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    cleanup();
    return result;
}

static bool ImportD3D11ExternalImage(
    const vk::Instance& instance, VkPhysicalDevice physical_device,
    vk::Device& device, VkFormat format, uint32_t width, uint32_t height,
    VkImageUsageFlags usage, VkExternalMemoryHandleTypeFlagBits handle_type,
    HANDLE handle, VkImage* image, VkDeviceMemory* memory, std::string* error) {
    if (handle == nullptr || image == nullptr || memory == nullptr ||
        width == 0 || height == 0) {
        if (error) *error = "invalid external image import arguments";
        return false;
    }
    *image = VK_NULL_HANDLE;
    *memory = VK_NULL_HANDLE;
    const auto& fn = device.fn();
    const VkDevice vk_device = device.handle();
    VkPhysicalDeviceExternalImageFormatInfo external_format{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
    external_format.handleType = handle_type;
    VkPhysicalDeviceImageFormatInfo2 format_info{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    format_info.format = format;
    format_info.type = VK_IMAGE_TYPE_2D;
    format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    format_info.usage = usage;
    format_info.pNext = &external_format;
    VkExternalImageFormatProperties external_properties{
        VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 properties{
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    properties.pNext = &external_properties;
    const auto get_format_properties =
        instance.loader().functions().vkGetPhysicalDeviceImageFormatProperties2;
    if (get_format_properties == nullptr) {
        if (error) *error =
            "vkGetPhysicalDeviceImageFormatProperties2 is unavailable";
        return false;
    }
    const VkResult format_result = get_format_properties(
        physical_device, &format_info, &properties);
    if (format_result != VK_SUCCESS ||
        (external_properties.externalMemoryProperties.externalMemoryFeatures &
         VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
        if (error) *error = "the D3D11 external image is not importable";
        return false;
    }
    VkExternalMemoryImageCreateInfo external_image{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external_image.handleTypes = handle_type;
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.pNext = &external_image;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {width, height, 1};
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = usage;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (fn.vkCreateImage(vk_device, &image_info, nullptr, image) != VK_SUCCESS) {
        if (error) *error = "vkCreateImage failed for the D3D11 external image";
        return false;
    }
    VkMemoryRequirements requirements{};
    fn.vkGetImageMemoryRequirements(vk_device, *image, &requirements);
    const auto get_handle_properties =
        reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            fn.vkGetDeviceProcAddr(vk_device, "vkGetMemoryWin32HandlePropertiesKHR"));
    if (get_handle_properties == nullptr) {
        fn.vkDestroyImage(vk_device, *image, nullptr);
        *image = VK_NULL_HANDLE;
        if (error) *error = "vkGetMemoryWin32HandlePropertiesKHR is unavailable";
        return false;
    }
    VkMemoryWin32HandlePropertiesKHR handle_properties{
        VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
    const VkResult handle_result = get_handle_properties(
        vk_device, handle_type, handle, &handle_properties);
    if (handle_result != VK_SUCCESS) {
        fn.vkDestroyImage(vk_device, *image, nullptr);
        *image = VK_NULL_HANDLE;
        if (error) {
            *error = "vkGetMemoryWin32HandlePropertiesKHR failed (VkResult " +
                     std::to_string(static_cast<int>(handle_result)) + ")";
        }
        return false;
    }
    const uint32_t compatible_types =
        requirements.memoryTypeBits & handle_properties.memoryTypeBits;
    uint32_t memory_type = device.FindMemoryType(
        compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == UINT32_MAX) {
        memory_type = device.FindMemoryType(compatible_types, 0);
    }
    if (memory_type == UINT32_MAX) {
        fn.vkDestroyImage(vk_device, *image, nullptr);
        *image = VK_NULL_HANDLE;
        if (error) *error = "no compatible memory type for the external image";
        return false;
    }
    VkMemoryDedicatedAllocateInfo dedicated{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = *image;
    VkImportMemoryWin32HandleInfoKHR import{
        VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import.handleType = handle_type;
    import.handle = handle;
    import.pNext = &dedicated;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memory_type;
    allocate.pNext = &import;
    if (fn.vkAllocateMemory(vk_device, &allocate, nullptr, memory) != VK_SUCCESS) {
        fn.vkDestroyImage(vk_device, *image, nullptr);
        *image = VK_NULL_HANDLE;
        if (error) *error = "vkAllocateMemory failed for the external image";
        return false;
    }
    if (fn.vkBindImageMemory(vk_device, *image, *memory, 0) != VK_SUCCESS) {
        fn.vkFreeMemory(vk_device, *memory, nullptr);
        fn.vkDestroyImage(vk_device, *image, nullptr);
        *memory = VK_NULL_HANDLE;
        *image = VK_NULL_HANDLE;
        if (error) *error = "vkBindImageMemory failed for the external image";
        return false;
    }
    return true;
}

struct LiveDepthBundle;



struct LiveDepthHandles {
    HANDLE color = nullptr;
    HANDLE flag = nullptr;
    HANDLE before = nullptr;
    HANDLE depth = nullptr;
    HANDLE reference = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t dxgi_format = 0;
    uint64_t adapter_luid = 0;
    bool has_adapter_luid = false;
    const GpuChecksum* expected = nullptr;
    const LiveDepthBundle* bundle = nullptr;
};

// Optional ABI 8 live bundle: 3 VBs, IB and 4 VS CBs packed into one shared
// R8_UINT texture.
struct LiveDepthBundle {
    HANDLE texture = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t vb_offset[3] = {};
    uint32_t vb_size[3] = {};
    uint32_t vb_stride[3] = {};
    uint32_t ib_offset = 0;
    uint32_t ib_size = 0;
    uint32_t cb_offset[4] = {};
    uint32_t cb_size[4] = {};
};

CapturedDrawReplayResult RunCapturedDepthBackgroundReplay(const std::string& capture_dir,
                                                          bool validation, bool control,
                                                          int gpu_index,
                                                          const LiveDepthHandles* live = nullptr) {
    CapturedDrawReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "game-depth-background-replay";
    result.validation_requested = validation;
    result.control = control;

    CapturedDepthBackgroundDraw draw;
    std::string error;
    if (!LoadCapturedDepthBackgroundDraw(capture_dir, &draw, &error)) {
        result.outcome = "unsupported-capture";
        result.error = error;
        return result;
    }
    result.draw_index = draw.draw_index;
    result.draw_type = "DrawIndexed";
    result.index_count = draw.index_count;
    result.width = draw.width;
    result.height = draw.height;
    result.rtv_samples = draw.rtv_samples;
    result.format = "R8G8B8A8_UNORM";
    result.vs_dxbc_hash = draw.vs_hash;
    result.ps_dxbc_hash = draw.ps_hash;
    if (draw.vs_hash != "0x9d5a11256c26965a" ||
        draw.ps_hash != "0xd8e97a3256713781") {
        result.outcome = "unsupported-shaders";
        result.error = "captured VS/PS hashes do not match the depth background pair";
        return result;
    }
    if (live != nullptr) {
        if (control) {
            result.outcome = "unsupported-live";
            result.error = "a live depth replay cannot run the negative control";
            return result;
        }
        if (live->color == nullptr || live->flag == nullptr ||
            live->before == nullptr || live->depth == nullptr ||
            live->expected == nullptr) {
            result.outcome = "unsupported-live";
            result.error = "null live depth texture or expected checksum";
            return result;
        }
        if (live->width != draw.width || live->height != draw.height) {
            result.outcome = "unsupported-live";
            result.error = "the live color extent does not match the captured draw";
            return result;
        }
        if (live->dxgi_format != draw.rtv_format) {
            result.outcome = "unsupported-live";
            result.error = "the live color format does not match the captured draw";
            return result;
        }
        if (draw.rtv_samples != 1 || draw.depth_samples != 1) {
            result.outcome = "unsupported-live";
            result.error = "the live depth path requires single-sample targets";
            return result;
        }
        if (live->bundle != nullptr) {
            const LiveDepthBundle& bundle = *live->bundle;
            const uint64_t bundle_size =
                static_cast<uint64_t>(bundle.width) * bundle.height;
            const auto in_bundle = [&](uint32_t offset, uint64_t size) {
                return size > 0 && static_cast<uint64_t>(offset) + size <= bundle_size;
            };
            bool bundle_ok = bundle.texture != nullptr && bundle.width > 0 &&
                             bundle.height > 0;
            for (size_t i = 0; i < 3 && bundle_ok; ++i) {
                bundle_ok =
                    bundle.vb_size[i] >= draw.vertex_bindings[i].data.size() &&
                    bundle.vb_stride[i] == draw.vertex_bindings[i].stride &&
                    in_bundle(bundle.vb_offset[i], bundle.vb_size[i]);
            }
            bundle_ok = bundle_ok &&
                        bundle.ib_size >= draw.index_data.size() &&
                        in_bundle(bundle.ib_offset, bundle.ib_size);
            for (size_t i = 0; i < 4 && bundle_ok; ++i) {
                bundle_ok =
                    bundle.cb_size[i] >= draw.constant_buffers[i].size() &&
                    in_bundle(bundle.cb_offset[i], bundle.cb_size[i]);
            }
            if (!bundle_ok) {
                result.outcome = "unsupported-live";
                result.error =
                    "the live depth bundle size or vertex stride does not match the capture";
                return result;
            }
        }
    }
    const bool use_live_bundle = live != nullptr && live->bundle != nullptr;
    wchar_t diff_text[8] = {};
    const bool reference_diff =
        live != nullptr && live->reference != nullptr &&
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_DEPTH_DIFF", diff_text, 8) > 0;

    const std::vector<uint8_t> vs_spirv(vultra::shaders::depth_background_vert.begin(),
                                        vultra::shaders::depth_background_vert.end());
    const std::vector<uint8_t> ps_spirv =
        control ? std::vector<uint8_t>(vultra::shaders::unity_sprite_control_frag.begin(),
                                       vultra::shaders::unity_sprite_control_frag.end())
                : std::vector<uint8_t>(vultra::shaders::depth_background_frag.begin(),
                                       vultra::shaders::depth_background_frag.end());
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));

    vk::Loader loader;
    if (!loader.Initialize(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, &error);
    if (!instance) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_messenger_active = instance->debug_messenger_active();
    result.validation_error_count = instance->validation_error_count();
    result.validation_note = std::string(instance->validation_note());
    if (live != nullptr) {
        log::Write(log::Level::Info, "vulkan",
                   std::string("live depth validation enabled=") +
                       (result.validation_enabled ? "1" : "0") +
                       " messenger=" +
                       (result.validation_messenger_active ? "1" : "0"));
    }
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = nullptr;
    if (live != nullptr && live->has_adapter_luid) {
        for (const auto& gpu : gpus) {
            if (!gpu.has_device_luid || gpu.device_luid != live->adapter_luid) {
                continue;
            }
            if (gpu.usable_for_benchmark()) {
                selected = &gpu;
                break;
            }
        }
        if (selected == nullptr) {
            result.outcome = "setup-failed";
            result.error = "no usable Vulkan GPU matches the D3D11 adapter LUID";
            return result;
        }
    } else {
        selected = SelectReplayGpu(gpus, gpu_index, &error);
    }
    if (selected == nullptr) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.vulkan_gpu = selected->name;
    auto device = vk::Device::Create(loader, *selected, validation, &error,
                                     live != nullptr, false, false,
                                     live != nullptr);
    if (!device) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();
    if (live != nullptr &&
        !selected->SupportsExtension(VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME)) {
        result.outcome = "setup-failed";
        result.error = "the live depth path requires VK_KHR_win32_keyed_mutex";
        return result;
    }

    // Optional cross-GPU handoff: render the captured draw on another GPU,
    // then upload the pixels into the shared color/flag textures on this
    // (presenting adapter) device through host memory.
    int alt_gpu = -1;
    if (live != nullptr) {
        wchar_t alt_text[16] = {};
        const DWORD alt_length = GetEnvironmentVariableW(
            L"VULTRA_LIVE_RENDER_ALT_GPU", alt_text, 16);
        if (alt_length > 0 && alt_length < 16) alt_gpu = _wtoi(alt_text);
    }
    // The deferred depth-reference call passes no expected checksum. In that
    // case the alt compare uses the capture's own reference checksum
    // (rtv_after), the same value the non-reference ABI supplies, so the
    // handoff can run alongside the reference path.
    const GpuChecksum* expected_sums = live != nullptr ? live->expected : nullptr;
    const bool alt_reference_available =
        live != nullptr && live->reference != nullptr;
    if (live != nullptr && alt_gpu >= 0 && !alt_reference_available) {
        log::Write(log::Level::Info, "vulkan",
                   "alt handoff skipped: no live reference texture");
    }
    if (live != nullptr && alt_gpu >= 0 && alt_reference_available) {
        // Copy the live before/depth contents to host memory so the second GPU
        // renders the same input the game produced, not the disk capture.
        vk::BufferAllocation before_host;
        vk::BufferAllocation depth_plane;
        vk::BufferAllocation stencil_plane;
        VkImage before_source = VK_NULL_HANDLE;
        VkDeviceMemory before_source_memory = VK_NULL_HANDLE;
        VkImage depth_source = VK_NULL_HANDLE;
        VkDeviceMemory depth_source_memory = VK_NULL_HANDLE;
        VkImage reference_source = VK_NULL_HANDLE;
        VkDeviceMemory reference_source_memory = VK_NULL_HANDLE;
        vk::BufferAllocation reference_pixels;
        vk::BufferAllocation reference_sums;
        vk::BufferAllocation reference_readback;
        VkImage bundle_source = VK_NULL_HANDLE;
        VkDeviceMemory bundle_source_memory = VK_NULL_HANDLE;
        vk::BufferAllocation bundle_host;
        VkShaderModule reference_checksum_shader = VK_NULL_HANDLE;
        VkDescriptorSetLayout reference_checksum_layout = VK_NULL_HANDLE;
        VkPipelineLayout reference_checksum_pipeline_layout = VK_NULL_HANDLE;
        VkPipeline reference_checksum_pipeline = VK_NULL_HANDLE;
        VkDescriptorPool reference_checksum_pool = VK_NULL_HANDLE;
        VkDescriptorSet reference_checksum_set = VK_NULL_HANDLE;
        const auto release_sources = [&]() {
            if (before_source != VK_NULL_HANDLE) {
                fn.vkDestroyImage(handle, before_source, nullptr);
            }
            if (before_source_memory != VK_NULL_HANDLE) {
                fn.vkFreeMemory(handle, before_source_memory, nullptr);
            }
            if (depth_source != VK_NULL_HANDLE) {
                fn.vkDestroyImage(handle, depth_source, nullptr);
            }
            if (depth_source_memory != VK_NULL_HANDLE) {
                fn.vkFreeMemory(handle, depth_source_memory, nullptr);
            }
            if (reference_source != VK_NULL_HANDLE) {
                fn.vkDestroyImage(handle, reference_source, nullptr);
            }
            if (reference_source_memory != VK_NULL_HANDLE) {
                fn.vkFreeMemory(handle, reference_source_memory, nullptr);
            }
            if (reference_checksum_pipeline != VK_NULL_HANDLE) {
                fn.vkDestroyPipeline(handle, reference_checksum_pipeline, nullptr);
            }
            if (reference_checksum_pipeline_layout != VK_NULL_HANDLE) {
                fn.vkDestroyPipelineLayout(handle, reference_checksum_pipeline_layout,
                                           nullptr);
            }
            if (reference_checksum_layout != VK_NULL_HANDLE) {
                fn.vkDestroyDescriptorSetLayout(handle, reference_checksum_layout,
                                                nullptr);
            }
            if (reference_checksum_pool != VK_NULL_HANDLE) {
                fn.vkDestroyDescriptorPool(handle, reference_checksum_pool, nullptr);
            }
            if (reference_checksum_shader != VK_NULL_HANDLE) {
                fn.vkDestroyShaderModule(handle, reference_checksum_shader, nullptr);
            }
            device->DestroyBuffer(reference_pixels);
            device->DestroyBuffer(reference_sums);
            device->DestroyBuffer(reference_readback);
            if (bundle_source != VK_NULL_HANDLE) {
                fn.vkDestroyImage(handle, bundle_source, nullptr);
            }
            if (bundle_source_memory != VK_NULL_HANDLE) {
                fn.vkFreeMemory(handle, bundle_source_memory, nullptr);
            }
            device->DestroyBuffer(bundle_host);
            device->DestroyBuffer(before_host);
            device->DestroyBuffer(depth_plane);
            device->DestroyBuffer(stencil_plane);
        };
        if (!ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_R8G8B8A8_UNORM, live->width, live->height,
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, live->before,
                &before_source, &before_source_memory, &error) ||
            !ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_D32_SFLOAT_S8_UINT, draw.depth_width,
                draw.depth_height, VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT, live->depth,
                &depth_source, &depth_source_memory, &error)) {
            release_sources();
            result.outcome = "setup-failed";
            result.error = error.empty() ? "live before/depth import failed" : error;
            return result;
        }
        if (live->reference != nullptr &&
            !ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_R8G8B8A8_UNORM, live->width, live->height,
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT,
                live->reference, &reference_source, &reference_source_memory,
                &error)) {
            release_sources();
            result.outcome = "setup-failed";
            result.error = error.empty() ? "live reference import failed" : error;
            return result;
        }
        if (reference_source != VK_NULL_HANDLE) {
            reference_pixels = device->CreateBuffer(
                static_cast<uint64_t>(live->width) * live->height * 4,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
            reference_sums = device->CreateBuffer(
                4 * sizeof(uint32_t),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
            reference_readback = device->CreateBuffer(
                4 * sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
            const std::vector<uint8_t> checksum_spirv(
                vultra::shaders::image_checksum.begin(),
                vultra::shaders::image_checksum.end());
            reference_checksum_shader = device->CreateShaderModule(
                checksum_spirv.data(), checksum_spirv.size(), &error);
            if (reference_pixels.buffer == VK_NULL_HANDLE ||
                reference_sums.buffer == VK_NULL_HANDLE ||
                reference_readback.mapped == nullptr ||
                reference_checksum_shader == VK_NULL_HANDLE) {
                release_sources();
                result.outcome = "setup-failed";
                result.error = "reference checksum resources failed";
                return result;
            }
            VkDescriptorSetLayoutBinding reference_bindings[2] = {};
            for (uint32_t binding = 0; binding < 2; ++binding) {
                reference_bindings[binding].binding = binding;
                reference_bindings[binding].descriptorType =
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                reference_bindings[binding].descriptorCount = 1;
                reference_bindings[binding].stageFlags =
                    VK_SHADER_STAGE_COMPUTE_BIT;
            }
            VkDescriptorSetLayoutCreateInfo reference_layout_info{
                VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            reference_layout_info.bindingCount = 2;
            reference_layout_info.pBindings = reference_bindings;
            VkPipelineLayoutCreateInfo reference_pipeline_layout_info{
                VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            VkComputePipelineCreateInfo reference_compute{
                VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            reference_compute.stage.sType =
                VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            reference_compute.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            reference_compute.stage.module = reference_checksum_shader;
            reference_compute.stage.pName = "main";
            VkDescriptorPoolSize reference_pool_size{};
            reference_pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            reference_pool_size.descriptorCount = 2;
            VkDescriptorPoolCreateInfo reference_pool_info{
                VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            reference_pool_info.maxSets = 1;
            reference_pool_info.poolSizeCount = 1;
            reference_pool_info.pPoolSizes = &reference_pool_size;
            bool checksum_ready =
                fn.vkCreateDescriptorSetLayout(handle, &reference_layout_info,
                                               nullptr,
                                               &reference_checksum_layout) ==
                    VK_SUCCESS;
            if (checksum_ready) {
                reference_pipeline_layout_info.setLayoutCount = 1;
                reference_pipeline_layout_info.pSetLayouts =
                    &reference_checksum_layout;
                checksum_ready =
                    fn.vkCreatePipelineLayout(handle, &reference_pipeline_layout_info,
                                              nullptr,
                                              &reference_checksum_pipeline_layout) ==
                    VK_SUCCESS;
            }
            if (checksum_ready) {
                reference_compute.layout = reference_checksum_pipeline_layout;
                checksum_ready =
                    fn.vkCreateComputePipelines(handle, VK_NULL_HANDLE, 1,
                                               &reference_compute, nullptr,
                                               &reference_checksum_pipeline) ==
                        VK_SUCCESS &&
                    fn.vkCreateDescriptorPool(handle, &reference_pool_info, nullptr,
                                              &reference_checksum_pool) ==
                        VK_SUCCESS;
            }
            if (checksum_ready) {
                VkDescriptorSetAllocateInfo reference_alloc{
                    VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                reference_alloc.descriptorPool = reference_checksum_pool;
                reference_alloc.descriptorSetCount = 1;
                reference_alloc.pSetLayouts = &reference_checksum_layout;
                checksum_ready =
                    fn.vkAllocateDescriptorSets(handle, &reference_alloc,
                                               &reference_checksum_set) == VK_SUCCESS;
            }
            if (!checksum_ready) {
                release_sources();
                result.outcome = "setup-failed";
                result.error = "reference checksum pipeline failed";
                return result;
            }
            VkDescriptorBufferInfo reference_infos[2] = {
                {reference_pixels.buffer, 0, VK_WHOLE_SIZE},
                {reference_sums.buffer, 0, 4 * sizeof(uint32_t)}};
            VkWriteDescriptorSet reference_writes[2] = {};
            for (uint32_t binding = 0; binding < 2; ++binding) {
                reference_writes[binding].sType =
                    VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                reference_writes[binding].dstSet = reference_checksum_set;
                reference_writes[binding].dstBinding = binding;
                reference_writes[binding].descriptorCount = 1;
                reference_writes[binding].descriptorType =
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                reference_writes[binding].pBufferInfo = &reference_infos[binding];
            }
            fn.vkUpdateDescriptorSets(handle, 2, reference_writes, 0, nullptr);
        }
        if (live->bundle != nullptr &&
            (!ImportD3D11ExternalImage(
                 *instance, selected->physical_device, *device,
                 VK_FORMAT_R8_UINT, live->bundle->width, live->bundle->height,
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT,
                 live->bundle->texture, &bundle_source, &bundle_source_memory,
                 &error) ||
             (bundle_host = device->CreateBuffer(
                  static_cast<uint64_t>(live->bundle->width) * live->bundle->height,
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  &error, true))
                     .buffer == VK_NULL_HANDLE)) {
            release_sources();
            result.outcome = "setup-failed";
            result.error = error.empty() ? "live bundle copy resources failed" : error;
            return result;
        }
        before_host = device->CreateBuffer(
            static_cast<uint64_t>(live->width) * live->height * 4,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        depth_plane = device->CreateBuffer(
            static_cast<uint64_t>(draw.depth_width) * draw.depth_height * 4,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        stencil_plane = device->CreateBuffer(
            static_cast<uint64_t>(draw.depth_width) * draw.depth_height,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        VkCommandBuffer copy_command = device->AllocateCommandBuffer(&error);
        VkFence copy_fence =
            copy_command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
        if (before_host.buffer == VK_NULL_HANDLE || before_host.mapped == nullptr ||
            depth_plane.buffer == VK_NULL_HANDLE || depth_plane.mapped == nullptr ||
            stencil_plane.buffer == VK_NULL_HANDLE || stencil_plane.mapped == nullptr ||
            copy_command == VK_NULL_HANDLE || copy_fence == VK_NULL_HANDLE) {
            if (copy_command != VK_NULL_HANDLE) device->FreeCommandBuffer(copy_command);
            if (copy_fence != VK_NULL_HANDLE) fn.vkDestroyFence(handle, copy_fence, nullptr);
            release_sources();
            result.outcome = "setup-failed";
            result.error = error.empty() ? "live before/depth copy setup failed" : error;
            return result;
        }
        VkCommandBufferBeginInfo copy_begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        copy_begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        fn.vkBeginCommandBuffer(copy_command, &copy_begin);
        VkImageMemoryBarrier copy_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        copy_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        copy_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        copy_barrier.subresourceRange.levelCount = 1;
        copy_barrier.subresourceRange.layerCount = 1;
        copy_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        copy_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        copy_barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        copy_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        copy_barrier.image = before_source;
        copy_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        fn.vkCmdPipelineBarrier(copy_command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &copy_barrier);
        copy_barrier.image = depth_source;
        copy_barrier.subresourceRange.aspectMask =
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        fn.vkCmdPipelineBarrier(copy_command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &copy_barrier);
        VkBufferImageCopy before_copy{};
        before_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        before_copy.imageSubresource.layerCount = 1;
        before_copy.imageExtent = {live->width, live->height, 1};
        fn.vkCmdCopyImageToBuffer(copy_command, before_source,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  before_host.buffer, 1, &before_copy);
        // A buffer copy takes a single aspect, so depth and stencil are copied
        // into separate planes and interleaved on the host.
        VkBufferImageCopy depth_copy{};
        depth_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        depth_copy.imageSubresource.layerCount = 1;
        depth_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
        fn.vkCmdCopyImageToBuffer(copy_command, depth_source,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  depth_plane.buffer, 1, &depth_copy);
        VkBufferImageCopy stencil_copy{};
        stencil_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
        stencil_copy.imageSubresource.layerCount = 1;
        stencil_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
        fn.vkCmdCopyImageToBuffer(copy_command, depth_source,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  stencil_plane.buffer, 1, &stencil_copy);
        if (reference_source != VK_NULL_HANDLE) {
            VkImageMemoryBarrier reference_barrier{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            reference_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_barrier.image = reference_source;
            reference_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            reference_barrier.subresourceRange.levelCount = 1;
            reference_barrier.subresourceRange.layerCount = 1;
            reference_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            reference_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            reference_barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
            reference_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            fn.vkCmdPipelineBarrier(copy_command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                    nullptr, 1, &reference_barrier);
            VkBufferImageCopy reference_copy{};
            reference_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            reference_copy.imageSubresource.layerCount = 1;
            reference_copy.imageExtent = {live->width, live->height, 1};
            fn.vkCmdCopyImageToBuffer(copy_command, reference_source,
                                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                      reference_pixels.buffer, 1, &reference_copy);
            // Reduce the reference on the GPU; only 16 bytes are read back.
            VkBufferMemoryBarrier reference_pixels_barrier{
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            reference_pixels_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            reference_pixels_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            reference_pixels_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_pixels_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_pixels_barrier.buffer = reference_pixels.buffer;
            reference_pixels_barrier.offset = 0;
            reference_pixels_barrier.size = VK_WHOLE_SIZE;
            fn.vkCmdPipelineBarrier(copy_command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                                    nullptr, 1, &reference_pixels_barrier, 0, nullptr);
            fn.vkCmdFillBuffer(copy_command, reference_sums.buffer, 0,
                               4 * sizeof(uint32_t), 0);
            VkBufferMemoryBarrier sums_barrier{
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            sums_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            sums_barrier.dstAccessMask =
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            sums_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            sums_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            sums_barrier.buffer = reference_sums.buffer;
            sums_barrier.offset = 0;
            sums_barrier.size = 4 * sizeof(uint32_t);
            fn.vkCmdPipelineBarrier(copy_command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                                    nullptr, 1, &sums_barrier, 0, nullptr);
            fn.vkCmdBindPipeline(copy_command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                 reference_checksum_pipeline);
            fn.vkCmdBindDescriptorSets(copy_command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       reference_checksum_pipeline_layout, 0, 1,
                                       &reference_checksum_set, 0, nullptr);
            const uint32_t pixel_count = live->width * live->height;
            fn.vkCmdDispatch(copy_command, (pixel_count + 255) / 256, 1, 1);
            VkBufferMemoryBarrier sums_read{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            sums_read.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            sums_read.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            sums_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            sums_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            sums_read.buffer = reference_sums.buffer;
            sums_read.offset = 0;
            sums_read.size = 4 * sizeof(uint32_t);
            fn.vkCmdPipelineBarrier(copy_command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                                    &sums_read, 0, nullptr);
            VkBufferCopy sums_copy{0, 0, 4 * sizeof(uint32_t)};
            fn.vkCmdCopyBuffer(copy_command, reference_sums.buffer,
                               reference_readback.buffer, 1, &sums_copy);
            if (bundle_source != VK_NULL_HANDLE) {
                VkImageMemoryBarrier bundle_barrier{
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                bundle_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bundle_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                bundle_barrier.image = bundle_source;
                bundle_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                bundle_barrier.subresourceRange.levelCount = 1;
                bundle_barrier.subresourceRange.layerCount = 1;
                bundle_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
                bundle_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                bundle_barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
                bundle_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                fn.vkCmdPipelineBarrier(copy_command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                        nullptr, 0, nullptr, 1, &bundle_barrier);
                VkBufferImageCopy bundle_copy{};
                bundle_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                bundle_copy.imageSubresource.layerCount = 1;
                bundle_copy.imageExtent = {live->bundle->width, live->bundle->height, 1};
                fn.vkCmdCopyImageToBuffer(copy_command, bundle_source,
                                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                          bundle_host.buffer, 1, &bundle_copy);
            }
        }
        fn.vkEndCommandBuffer(copy_command);
        VkDeviceMemory copy_keyed_memories[3] = {before_source_memory,
                                                 reference_source_memory,
                                                 bundle_source_memory};
        uint64_t copy_acquire_keys[3] = {1, 1, 1};
        uint64_t copy_release_keys[3] = {0, 0, 0};
        uint32_t copy_timeouts[3] = {5000, 5000, 5000};
        uint32_t copy_keyed_count = reference_source != VK_NULL_HANDLE ? 2u : 1u;
        if (bundle_source != VK_NULL_HANDLE) ++copy_keyed_count;
        VkWin32KeyedMutexAcquireReleaseInfoKHR copy_keyed{
            VK_STRUCTURE_TYPE_WIN32_KEYED_MUTEX_ACQUIRE_RELEASE_INFO_KHR};
        copy_keyed.acquireCount = copy_keyed_count;
        copy_keyed.pAcquireSyncs = copy_keyed_memories;
        copy_keyed.pAcquireKeys = copy_acquire_keys;
        copy_keyed.pAcquireTimeouts = copy_timeouts;
        copy_keyed.releaseCount = copy_keyed_count;
        copy_keyed.pReleaseSyncs = copy_keyed_memories;
        copy_keyed.pReleaseKeys = copy_release_keys;
        VkSubmitInfo copy_submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        copy_submit.commandBufferCount = 1;
        copy_submit.pCommandBuffers = &copy_command;
        copy_submit.pNext = &copy_keyed;
        const bool copied =
            fn.vkQueueSubmit(device->queue(), 1, &copy_submit, copy_fence) == VK_SUCCESS &&
            fn.vkWaitForFences(handle, 1, &copy_fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
        if (!copied) fn.vkDeviceWaitIdle(handle);
        // Read the reduced reference sums before the source buffers are
        // released below.
        uint32_t reference_sum_words[4] = {};
        const bool reference_sums_available =
            copied && reference_readback.mapped != nullptr &&
            reference_source != VK_NULL_HANDLE;
        if (reference_sums_available) {
            std::memcpy(reference_sum_words, reference_readback.mapped,
                        sizeof(reference_sum_words));
        }
        fn.vkDestroyFence(handle, copy_fence, nullptr);
        device->FreeCommandBuffer(copy_command);
        std::filesystem::path live_capture;
        if (copied) {
            live_capture = MakeTempDir(&error);
        }
        if (copied && !live_capture.empty()) {
            std::error_code copy_ec;
            const std::filesystem::path source =
                platform::WideFromUtf8(capture_dir);
            std::filesystem::copy(source, live_capture,
                                  std::filesystem::copy_options::recursive |
                                      std::filesystem::copy_options::overwrite_existing,
                                  copy_ec);
            std::vector<uint8_t> before_bytes(
                static_cast<const uint8_t*>(before_host.mapped),
                static_cast<const uint8_t*>(before_host.mapped) +
                    static_cast<size_t>(live->width) * live->height * 4);
            // D32_FLOAT_S8X24 texels: 4-byte depth, 1-byte stencil, 3 pad.
            const size_t samples =
                static_cast<size_t>(draw.depth_width) * draw.depth_height;
            std::vector<uint8_t> depth_bytes(samples * 8, 0);
            const auto* depth_values = static_cast<const uint8_t*>(depth_plane.mapped);
            const auto* stencil_values =
                static_cast<const uint8_t*>(stencil_plane.mapped);
            for (size_t sample = 0; sample < samples; ++sample) {
                std::memcpy(depth_bytes.data() + sample * 8,
                            depth_values + sample * 4, 4);
                depth_bytes[sample * 8 + 4] = stencil_values[sample];
            }
            // Overwrite the captured vertex/index/constant data with the live
            // bundle contents so the second GPU renders the live draw state.
            bool bundle_written = true;
            if (bundle_host.mapped != nullptr && live->bundle != nullptr) {
                const auto* bundle_bytes =
                    static_cast<const uint8_t*>(bundle_host.mapped);
                const auto write_range = [&](const std::string& name,
                                             uint32_t offset,
                                             uint32_t size) {
                    const std::filesystem::path path = live_capture / name;
                    std::error_code file_ec;
                    const auto existing = std::filesystem::file_size(path, file_ec);
                    if (file_ec) return true;  // not part of this capture
                    const uint32_t write_size = static_cast<uint32_t>(
                        (std::min)(static_cast<uintmax_t>(size), existing));
                    if (write_size == 0 || offset + write_size >
                                              live->bundle->width *
                                                  live->bundle->height) {
                        return true;
                    }
                    std::vector<uint8_t> range(bundle_bytes + offset,
                                              bundle_bytes + offset + write_size);
                    return WriteFile(path, range);
                };
                for (uint32_t slot = 0; slot < 3; ++slot) {
                    if (live->bundle->vb_size[slot] == 0) continue;
                    bundle_written =
                        write_range("vb" + std::to_string(slot) + ".bin",
                                    live->bundle->vb_offset[slot],
                                    live->bundle->vb_size[slot]) &&
                        bundle_written;
                }
                bundle_written = write_range("ib.bin", live->bundle->ib_offset,
                                             live->bundle->ib_size) &&
                                 bundle_written;
                for (uint32_t cb = 0; cb < 4; ++cb) {
                    if (live->bundle->cb_size[cb] == 0) continue;
                    bundle_written =
                        write_range("vs_cb" + std::to_string(cb) + ".bin",
                                    live->bundle->cb_offset[cb],
                                    live->bundle->cb_size[cb]) &&
                        bundle_written;
                }
            }
            if (copy_ec || !WriteFile(live_capture / "rtv_before.bin", before_bytes) ||
                !WriteFile(live_capture / "depth_before.bin", depth_bytes) ||
                !bundle_written) {
                std::filesystem::remove_all(live_capture, copy_ec);
                release_sources();
                result.outcome = "setup-failed";
                result.error = "could not stage the live before/depth capture";
                return result;
            }
        }
        release_sources();
        if (!copied || live_capture.empty()) {
            result.outcome = "failed";
            result.error = "could not copy the live before/depth contents";
            return result;
        }
        const CapturedDrawReplayResult offload = RunCapturedDepthBackgroundReplay(
            live_capture.string(), validation, false, alt_gpu, nullptr);
        {
            std::error_code remove_ec;
            std::filesystem::remove_all(live_capture, remove_ec);
        }
        // The offload renders the live state, so its comparison against the
        // captured RTV is expected to differ; the live reference compare
        // below is the meaningful one.
        if (offload.rendered_pixels.empty()) {
            result.outcome = "failed";
            result.error = offload.error.empty()
                               ? "cross-GPU render produced no image"
                               : "cross-GPU render failed: " + offload.error;
            return result;
        }
        if (offload.rendered_pixels.size() !=
            static_cast<size_t>(live->width) * live->height * 4) {
            result.outcome = "failed";
            result.error = "cross-GPU render extent does not match the live target";
            return result;
        }
        const GpuChecksum actual = ComputeGpuChecksum(
            offload.rendered_pixels.data(), offload.rendered_pixels.size());
        GpuChecksum reference_checksum_value{};
        if (reference_sums_available) {
            for (int word = 0; word < 4; ++word) {
                reference_checksum_value.values[word] = reference_sum_words[word];
            }
            expected_sums = &reference_checksum_value;
            log::Write(log::Level::Info, "vulkan",
                       "alt handoff uses the live reference sums (GPU reduction)");
        }
        const uint32_t flag_value =
            (expected_sums != nullptr && actual == *expected_sums) ? 1u : 0u;
        if (expected_sums != nullptr) {
            const auto words = [](const uint32_t values[4]) {
                return std::to_string(values[0]) + "," +
                       std::to_string(values[1]) + "," +
                       std::to_string(values[2]) + "," +
                       std::to_string(values[3]);
            };
            log::Write(log::Level::Info, "vulkan",
                       "alt handoff sums actual=" + words(actual.values) +
                           " expected=" + words(expected_sums->values) +
                           " flag=" + std::to_string(flag_value));
        }

        VkImage handoff_color = VK_NULL_HANDLE;
        VkDeviceMemory handoff_color_memory = VK_NULL_HANDLE;
        VkImage handoff_flag = VK_NULL_HANDLE;
        VkDeviceMemory handoff_flag_memory = VK_NULL_HANDLE;
        vk::BufferAllocation color_staging;
        vk::BufferAllocation flag_staging;
        const auto release_handoff = [&]() {
            if (handoff_color != VK_NULL_HANDLE) {
                fn.vkDestroyImage(handle, handoff_color, nullptr);
            }
            if (handoff_color_memory != VK_NULL_HANDLE) {
                fn.vkFreeMemory(handle, handoff_color_memory, nullptr);
            }
            if (handoff_flag != VK_NULL_HANDLE) {
                fn.vkDestroyImage(handle, handoff_flag, nullptr);
            }
            if (handoff_flag_memory != VK_NULL_HANDLE) {
                fn.vkFreeMemory(handle, handoff_flag_memory, nullptr);
            }
            device->DestroyBuffer(color_staging);
            device->DestroyBuffer(flag_staging);
        };
        if (!ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_R8G8B8A8_UNORM, live->width, live->height,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, live->color,
                &handoff_color, &handoff_color_memory, &error) ||
            !ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_R8_UINT, 1, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, live->flag,
                &handoff_flag, &handoff_flag_memory, &error)) {
            release_handoff();
            result.outcome = "setup-failed";
            result.error = error.empty() ? "shared handoff import failed" : error;
            return result;
        }
        color_staging = device->CreateBuffer(
            offload.rendered_pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        flag_staging = device->CreateBuffer(
            sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        if (color_staging.buffer == VK_NULL_HANDLE ||
            color_staging.mapped == nullptr || flag_staging.buffer == VK_NULL_HANDLE ||
            flag_staging.mapped == nullptr) {
            release_handoff();
            result.outcome = "setup-failed";
            result.error = error.empty() ? "handoff staging buffer failed" : error;
            return result;
        }
        std::memcpy(color_staging.mapped, offload.rendered_pixels.data(),
                    offload.rendered_pixels.size());
        std::memcpy(flag_staging.mapped, &flag_value, sizeof(flag_value));

        VkCommandBuffer command = device->AllocateCommandBuffer(&error);
        VkFence fence = command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
        if (command == VK_NULL_HANDLE || fence == VK_NULL_HANDLE) {
            if (command != VK_NULL_HANDLE) device->FreeCommandBuffer(command);
            if (fence != VK_NULL_HANDLE) fn.vkDestroyFence(handle, fence, nullptr);
            release_handoff();
            result.outcome = "setup-failed";
            result.error = error.empty() ? "handoff command buffer failed" : error;
            return result;
        }
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        fn.vkBeginCommandBuffer(command, &begin);
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.layerCount = 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.image = handoff_color;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &barrier);
        barrier.image = handoff_flag;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &barrier);
        VkBufferImageCopy color_copy{};
        color_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        color_copy.imageSubresource.layerCount = 1;
        color_copy.imageExtent = {live->width, live->height, 1};
        fn.vkCmdCopyBufferToImage(command, color_staging.buffer, handoff_color,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &color_copy);
        VkBufferImageCopy flag_copy{};
        flag_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        flag_copy.imageSubresource.layerCount = 1;
        flag_copy.imageExtent = {1, 1, 1};
        fn.vkCmdCopyBufferToImage(command, flag_staging.buffer, handoff_flag,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &flag_copy);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.image = handoff_color;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &barrier);
        barrier.image = handoff_flag;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &barrier);
        fn.vkEndCommandBuffer(command);
        VkDeviceMemory keyed_memories[2] = {handoff_color_memory,
                                           handoff_flag_memory};
        uint64_t acquire_keys[2] = {0, 0};
        uint32_t acquire_timeouts[2] = {5000, 5000};
        uint64_t release_keys[2] = {1, 1};
        VkWin32KeyedMutexAcquireReleaseInfoKHR keyed{
            VK_STRUCTURE_TYPE_WIN32_KEYED_MUTEX_ACQUIRE_RELEASE_INFO_KHR};
        keyed.acquireCount = 2;
        keyed.pAcquireSyncs = keyed_memories;
        keyed.pAcquireKeys = acquire_keys;
        keyed.pAcquireTimeouts = acquire_timeouts;
        keyed.releaseCount = 2;
        keyed.pReleaseSyncs = keyed_memories;
        keyed.pReleaseKeys = release_keys;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        submit.pNext = &keyed;
        const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
        const bool submitted =
            submit_result == VK_SUCCESS &&
            fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
        if (!submitted) fn.vkDeviceWaitIdle(handle);
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        release_handoff();
        if (!submitted) {
            result.outcome = "failed";
            result.error = "shared handoff submit/wait failed";
            return result;
        }
        result.shared_texture_ok = true;
        result.flag_texture_ok = true;
        result.render_ok = true;
        result.vulkan_gpu = selected->name + " <- handoff from GPU " +
                           std::to_string(alt_gpu);
        log::Write(log::Level::Info, "vulkan",
                   "live cross-GPU handoff: rendered on GPU " +
                       std::to_string(alt_gpu) +
                       ", presented/handed off on " + selected->name);
        return result;
    }


    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule ps = VK_NULL_HANDLE;
    vk::ImageAllocation color_image;
    vk::ImageAllocation texture_image;
    vk::ImageAllocation depth_image;
    vk::BufferAllocation color_upload;
    vk::BufferAllocation texture_upload;
    vk::BufferAllocation depth_upload;
    vk::BufferAllocation readback;
    std::array<vk::BufferAllocation, 3> vertex_buffers;
    std::array<vk::BufferAllocation, 4> uniform_buffers;
    vk::BufferAllocation index_buffer;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout ubo_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout texture_layout = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkDescriptorSet ubo_set = VK_NULL_HANDLE;
    VkDescriptorSet texture_set = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkImage live_color_image = VK_NULL_HANDLE;
    VkDeviceMemory live_color_memory = VK_NULL_HANDLE;
    VkImage live_before_image = VK_NULL_HANDLE;
    VkDeviceMemory live_before_memory = VK_NULL_HANDLE;
    VkImage live_flag_image = VK_NULL_HANDLE;
    VkDeviceMemory live_flag_memory = VK_NULL_HANDLE;
    VkImage live_depth_image = VK_NULL_HANDLE;
    VkDeviceMemory live_depth_memory = VK_NULL_HANDLE;
    VkImage live_bundle_image = VK_NULL_HANDLE;
    VkDeviceMemory live_bundle_memory = VK_NULL_HANDLE;
    vk::BufferAllocation live_bundle_buffer;
    VkImage live_reference_image = VK_NULL_HANDLE;
    VkDeviceMemory live_reference_memory = VK_NULL_HANDLE;
    vk::BufferAllocation reference_source;
    vk::BufferAllocation reference_result;
    vk::BufferAllocation checksum_readback_live;
    vk::BufferAllocation reference_readback_live;
    vk::BufferAllocation flag_readback_live;
    vk::BufferAllocation color_diff_readback;
    vk::BufferAllocation reference_diff_readback;
    VkDescriptorSet reference_set = VK_NULL_HANDLE;
    VkShaderModule compare_shader = VK_NULL_HANDLE;
    VkDescriptorSetLayout compare_layout = VK_NULL_HANDLE;
    VkPipeline compare_pipeline = VK_NULL_HANDLE;
    VkPipelineLayout compare_pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorPool compare_pool = VK_NULL_HANDLE;
    VkDescriptorSet compare_set = VK_NULL_HANDLE;
    VkShaderModule checksum_shader = VK_NULL_HANDLE;
    VkShaderModule flag_shader = VK_NULL_HANDLE;
    VkDescriptorSetLayout checksum_layout = VK_NULL_HANDLE;
    VkPipeline checksum_pipeline = VK_NULL_HANDLE;
    VkPipelineLayout checksum_pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorPool checksum_pool = VK_NULL_HANDLE;
    VkDescriptorSet checksum_set = VK_NULL_HANDLE;
    VkDescriptorSetLayout flag_layout = VK_NULL_HANDLE;
    VkPipeline flag_pipeline = VK_NULL_HANDLE;
    VkPipelineLayout flag_pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorPool flag_pool = VK_NULL_HANDLE;
    VkDescriptorSet flag_set = VK_NULL_HANDLE;
    vk::BufferAllocation checksum_source;
    vk::BufferAllocation checksum_result;
    vk::BufferAllocation flag_result;

    const auto cleanup = [&]() {
        if (checksum_pipeline != VK_NULL_HANDLE) {
            fn.vkDestroyPipeline(handle, checksum_pipeline, nullptr);
        }
        if (flag_pipeline != VK_NULL_HANDLE) {
            fn.vkDestroyPipeline(handle, flag_pipeline, nullptr);
        }
        if (checksum_pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, checksum_pipeline_layout, nullptr);
        }
        if (flag_pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, flag_pipeline_layout, nullptr);
        }
        if (checksum_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, checksum_pool, nullptr);
        }
        if (flag_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, flag_pool, nullptr);
        }
        if (checksum_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, checksum_layout, nullptr);
        }
        if (flag_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, flag_layout, nullptr);
        }
        if (checksum_shader != VK_NULL_HANDLE) {
            fn.vkDestroyShaderModule(handle, checksum_shader, nullptr);
        }
        if (flag_shader != VK_NULL_HANDLE) {
            fn.vkDestroyShaderModule(handle, flag_shader, nullptr);
        }
        if (live_color_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, live_color_memory, nullptr);
            live_color_memory = VK_NULL_HANDLE;
        }
        if (live_color_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, live_color_image, nullptr);
            live_color_image = VK_NULL_HANDLE;
        }
        if (live_before_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, live_before_memory, nullptr);
            live_before_memory = VK_NULL_HANDLE;
        }
        if (live_before_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, live_before_image, nullptr);
            live_before_image = VK_NULL_HANDLE;
        }
        if (live_flag_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, live_flag_memory, nullptr);
            live_flag_memory = VK_NULL_HANDLE;
        }
        if (live_flag_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, live_flag_image, nullptr);
            live_flag_image = VK_NULL_HANDLE;
        }
        if (live_depth_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, live_depth_memory, nullptr);
            live_depth_memory = VK_NULL_HANDLE;
        }
        if (live_depth_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, live_depth_image, nullptr);
            live_depth_image = VK_NULL_HANDLE;
        }
        if (live_bundle_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, live_bundle_memory, nullptr);
            live_bundle_memory = VK_NULL_HANDLE;
        }
        if (live_bundle_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, live_bundle_image, nullptr);
            live_bundle_image = VK_NULL_HANDLE;
        }
        if (live_reference_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, live_reference_memory, nullptr);
            live_reference_memory = VK_NULL_HANDLE;
        }
        if (live_reference_image != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, live_reference_image, nullptr);
            live_reference_image = VK_NULL_HANDLE;
        }
        if (compare_pipeline != VK_NULL_HANDLE) {
            fn.vkDestroyPipeline(handle, compare_pipeline, nullptr);
        }
        if (compare_pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, compare_pipeline_layout, nullptr);
        }
        if (compare_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, compare_pool, nullptr);
        }
        if (compare_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, compare_layout, nullptr);
        }
        if (compare_shader != VK_NULL_HANDLE) {
            fn.vkDestroyShaderModule(handle, compare_shader, nullptr);
        }
        device->DestroyBuffer(reference_source);
        device->DestroyBuffer(reference_result);
        device->DestroyBuffer(checksum_readback_live);
        device->DestroyBuffer(reference_readback_live);
        device->DestroyBuffer(flag_readback_live);
        device->DestroyBuffer(color_diff_readback);
        device->DestroyBuffer(reference_diff_readback);
        device->DestroyBuffer(live_bundle_buffer);
        device->DestroyBuffer(checksum_source);
        device->DestroyBuffer(checksum_result);
        device->DestroyBuffer(flag_result);
        if (pipeline != VK_NULL_HANDLE) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (framebuffer != VK_NULL_HANDLE) {
            fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        }
        if (render_pass != VK_NULL_HANDLE) {
            fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        }
        if (pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        }
        if (descriptor_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, descriptor_pool, nullptr);
        }
        if (texture_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, texture_layout, nullptr);
        }
        if (ubo_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, ubo_layout, nullptr);
        }
        if (sampler != VK_NULL_HANDLE) fn.vkDestroySampler(handle, sampler, nullptr);
        device->DestroyImage(color_image);
        device->DestroyImage(texture_image);
        device->DestroyImage(depth_image);
        device->DestroyBuffer(color_upload);
        device->DestroyBuffer(texture_upload);
        device->DestroyBuffer(depth_upload);
        device->DestroyBuffer(readback);
        for (auto& buffer : vertex_buffers) device->DestroyBuffer(buffer);
        for (auto& buffer : uniform_buffers) device->DestroyBuffer(buffer);
        device->DestroyBuffer(index_buffer);
        if (vs != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, ps, nullptr);
    };

    vs = device->CreateShaderModule(vs_spirv.data(), vs_spirv.size(), &error);
    ps = device->CreateShaderModule(ps_spirv.data(), ps_spirv.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "depth background shader module creation failed" : error;
        cleanup();
        return result;
    }

    if (live != nullptr) {
        if (draw.rtv_format != 28) {
            result.outcome = "unsupported-live";
            result.error = "the live depth path currently supports R8G8B8A8_UNORM";
            cleanup();
            return result;
        }
        if (!ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_R8G8B8A8_UNORM, draw.width, draw.height,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, live->color,
                &live_color_image, &live_color_memory, &error) ||
            !ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_R8G8B8A8_UNORM, draw.width, draw.height,
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, live->before,
                &live_before_image, &live_before_memory, &error) ||
            !ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_R8_UINT, 1, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, live->flag,
                &live_flag_image, &live_flag_memory, &error) ||
            !ImportD3D11ExternalImage(
                *instance, selected->physical_device, *device,
                VK_FORMAT_D32_SFLOAT_S8_UINT, draw.depth_width, draw.depth_height,
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT, live->depth,
                &live_depth_image, &live_depth_memory, &error)) {
            result.outcome = "setup-failed";
            result.error = error.empty() ? "live depth image import failed" : error;
            cleanup();
            return result;
        }
        if (use_live_bundle) {
            const LiveDepthBundle& bundle = *live->bundle;
            if (!ImportD3D11ExternalImage(
                    *instance, selected->physical_device, *device,
                    VK_FORMAT_R8_UINT, bundle.width, bundle.height,
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT,
                    bundle.texture, &live_bundle_image, &live_bundle_memory,
                    &error)) {
                result.outcome = "setup-failed";
                result.error = error.empty() ? "live depth bundle import failed"
                                             : error;
                cleanup();
                return result;
            }
            live_bundle_buffer = device->CreateBuffer(
                static_cast<uint64_t>(bundle.width) * bundle.height,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
            if (live_bundle_buffer.buffer == VK_NULL_HANDLE) {
                result.outcome = "setup-failed";
                result.error = error.empty() ? "live depth bundle buffer failed"
                                             : error;
                cleanup();
                return result;
            }
        }
        if (live->reference != nullptr) {
            if (!ImportD3D11ExternalImage(
                    *instance, selected->physical_device, *device,
                    VK_FORMAT_R8G8B8A8_UNORM, draw.width, draw.height,
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT,
                    live->reference, &live_reference_image,
                    &live_reference_memory, &error)) {
                result.outcome = "setup-failed";
                result.error = error.empty() ? "live depth reference import failed"
                                             : error;
                cleanup();
                return result;
            }
        }
    }

    color_image = device->CreateImage2D(
        draw.width, draw.height, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    texture_image = device->CreateImage2D(
        draw.texture_width, draw.texture_height, VK_FORMAT_BC3_UNORM_BLOCK,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error, true, draw.texture_mips);
    depth_image = device->CreateImage2D(
        draw.depth_width, draw.depth_height, VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, &error);
    if (live == nullptr) {
        color_upload = device->CreateBuffer(
            draw.before.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    texture_upload = device->CreateBuffer(
        draw.texture_chain.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    std::vector<uint8_t> depth_data;
    if (live == nullptr) {
        depth_data = PackDepthAspect(draw.depth_format, draw.depth_width,
                                     draw.depth_height, draw.depth_before);
        if (depth_data.empty()) {
            result.outcome = "setup-failed";
            result.error = "captured depth aspect could not be packed";
            cleanup();
            return result;
        }
        depth_upload = device->CreateBuffer(
            depth_data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        readback = device->CreateBuffer(
            draw.after.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    if (!use_live_bundle) {
        for (size_t i = 0; i < draw.vertex_bindings.size(); ++i) {
            vertex_buffers[i] = device->CreateBuffer(
                draw.vertex_bindings[i].data.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
        }
        for (size_t i = 0; i < 4; ++i) {
            uniform_buffers[i] = device->CreateBuffer(
                draw.constant_buffers[i].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
        }
        index_buffer = device->CreateBuffer(
            draw.index_data.size(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    if (!color_image.image || !texture_image.image || !depth_image.image ||
        (live == nullptr &&
         (!color_upload.buffer || !depth_upload.buffer || !readback.buffer)) ||
        !texture_upload.buffer ||
        (!use_live_bundle && !index_buffer.buffer)) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "depth background resource creation failed" : error;
        cleanup();
        return result;
    }
    if (!use_live_bundle) {
        for (const auto& buffer : vertex_buffers) {
            if (!buffer.buffer) {
                result.outcome = "setup-failed";
                result.error = "depth background vertex buffer creation failed";
                cleanup();
                return result;
            }
        }
        for (const auto& buffer : uniform_buffers) {
            if (!buffer.buffer) {
                result.outcome = "setup-failed";
                result.error = "depth background constant buffer creation failed";
                cleanup();
                return result;
            }
        }
    }
    if (live == nullptr) {
        std::memcpy(color_upload.mapped, draw.before.data(), draw.before.size());
        std::memcpy(depth_upload.mapped, depth_data.data(), depth_data.size());
    }
    std::memcpy(texture_upload.mapped, draw.texture_chain.data(),
                draw.texture_chain.size());
    if (!use_live_bundle) {
        std::memcpy(index_buffer.mapped, draw.index_data.data(), draw.index_data.size());
        for (size_t i = 0; i < draw.vertex_bindings.size(); ++i) {
            std::memcpy(vertex_buffers[i].mapped, draw.vertex_bindings[i].data.data(),
                        draw.vertex_bindings[i].data.size());
        }
        for (size_t i = 0; i < 4; ++i) {
            std::memcpy(uniform_buffers[i].mapped, draw.constant_buffers[i].data(),
                        draw.constant_buffers[i].size());
        }
    }

    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter = VK_FILTER_LINEAR;
    sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.minLod = 0.0f;
    sampler_info.maxLod = static_cast<float>(draw.texture_mips - 1);
    if (fn.vkCreateSampler(handle, &sampler_info, nullptr, &sampler) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateSampler failed";
        cleanup();
        return result;
    }

    VkDescriptorSetLayoutBinding ubo_bindings[4] = {};
    for (uint32_t i = 0; i < 4; ++i) {
        ubo_bindings[i].binding = i;
        ubo_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        ubo_bindings[i].descriptorCount = 1;
        ubo_bindings[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    }
    VkDescriptorSetLayoutCreateInfo ubo_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ubo_layout_info.bindingCount = 4;
    ubo_layout_info.pBindings = ubo_bindings;
    if (fn.vkCreateDescriptorSetLayout(handle, &ubo_layout_info, nullptr, &ubo_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorSetLayout (UBO) failed";
        cleanup();
        return result;
    }
    VkDescriptorSetLayoutBinding texture_binding{};
    texture_binding.binding = 0;
    texture_binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    texture_binding.descriptorCount = 1;
    texture_binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo texture_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    texture_layout_info.bindingCount = 1;
    texture_layout_info.pBindings = &texture_binding;
    if (fn.vkCreateDescriptorSetLayout(handle, &texture_layout_info, nullptr,
                                       &texture_layout) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorSetLayout (texture) failed";
        cleanup();
        return result;
    }
    const VkDescriptorSetLayout set_layouts[2] = {ubo_layout, texture_layout};
    VkPipelineLayoutCreateInfo pipeline_layout_info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 2;
    pipeline_layout_info.pSetLayouts = set_layouts;
    if (fn.vkCreatePipelineLayout(handle, &pipeline_layout_info, nullptr, &pipeline_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreatePipelineLayout failed";
        cleanup();
        return result;
    }
    VkDescriptorPoolSize pool_sizes[2] = {};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    pool_sizes[0].descriptorCount = 4;
    pool_sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_sizes[1].descriptorCount = 1;
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 2;
    pool_info.poolSizeCount = 2;
    pool_info.pPoolSizes = pool_sizes;
    if (fn.vkCreateDescriptorPool(handle, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorPool failed";
        cleanup();
        return result;
    }
    VkDescriptorSetAllocateInfo allocate_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate_info.descriptorPool = descriptor_pool;
    allocate_info.descriptorSetCount = 2;
    allocate_info.pSetLayouts = set_layouts;
    VkDescriptorSet sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    if (fn.vkAllocateDescriptorSets(handle, &allocate_info, sets) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkAllocateDescriptorSets failed";
        cleanup();
        return result;
    }
    ubo_set = sets[0];
    texture_set = sets[1];
    VkDescriptorBufferInfo buffer_infos[4] = {};
    VkWriteDescriptorSet ubo_writes[4] = {};
    for (uint32_t i = 0; i < 4; ++i) {
        const VkBuffer ubo_buffer =
            use_live_bundle ? live_bundle_buffer.buffer : uniform_buffers[i].buffer;
        const VkDeviceSize ubo_offset =
            use_live_bundle ? live->bundle->cb_offset[i] : 0;
        const VkDeviceSize ubo_size =
            use_live_bundle ? live->bundle->cb_size[i]
                            : draw.constant_buffers[i].size();
        buffer_infos[i] = {ubo_buffer, ubo_offset, ubo_size};
        ubo_writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        ubo_writes[i].dstSet = ubo_set;
        ubo_writes[i].dstBinding = i;
        ubo_writes[i].descriptorCount = 1;
        ubo_writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        ubo_writes[i].pBufferInfo = &buffer_infos[i];
    }
    VkDescriptorImageInfo image_info{};
    image_info.sampler = sampler;
    image_info.imageView = texture_image.view;
    image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet writes[5] = {};
    for (uint32_t i = 0; i < 4; ++i) {
        writes[i] = ubo_writes[i];
    }
    writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[4].dstSet = texture_set;
    writes[4].dstBinding = 0;
    writes[4].descriptorCount = 1;
    writes[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[4].pImageInfo = &image_info;
    fn.vkUpdateDescriptorSets(handle, 5, writes, 0, nullptr);

    VkAttachmentDescription attachments[2] = {};
    attachments[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    attachments[1].format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference color_reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_reference{
        1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_reference;
    subpass.pDepthStencilAttachment = &depth_reference;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = 2;
    render_pass_info.pAttachments = attachments;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    if (fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateRenderPass failed";
        cleanup();
        return result;
    }
    const VkImageView framebuffer_views[2] = {color_image.view, depth_image.view};
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 2;
    framebuffer_info.pAttachments = framebuffer_views;
    framebuffer_info.width = draw.width;
    framebuffer_info.height = draw.height;
    framebuffer_info.layers = 1;
    if (fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateFramebuffer failed";
        cleanup();
        return result;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    VkVertexInputBindingDescription vertex_bindings[3] = {};
    std::array<VkVertexInputAttributeDescription, 3> attributes{};
    for (size_t i = 0; i < draw.vertex_bindings.size(); ++i) {
        vertex_bindings[i] = {draw.vertex_bindings[i].slot,
                              draw.vertex_bindings[i].stride,
                              VK_VERTEX_INPUT_RATE_VERTEX};
    }
    for (size_t i = 0; i < draw.attributes.size(); ++i) {
        VkFormat attribute_format = VK_FORMAT_UNDEFINED;
        if (!ToVkVertexFormat(draw.attributes[i].format, draw.attributes[i].location,
                              &attribute_format)) {
            result.outcome = "unsupported-capture";
            result.error = "captured vertex format is not supported";
            cleanup();
            return result;
        }
        attributes[i] = {draw.attributes[i].location, draw.attributes[i].slot,
                         attribute_format, draw.attributes[i].offset};
    }
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex_input.vertexBindingDescriptionCount =
        static_cast<uint32_t>(draw.vertex_bindings.size());
    vertex_input.pVertexBindingDescriptions = vertex_bindings;
    vertex_input.vertexAttributeDescriptionCount = 3;
    vertex_input.pVertexAttributeDescriptions = attributes.data();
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
    rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth_stencil{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_FALSE;
    depth_stencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    depth_stencil.depthBoundsTestEnable = VK_FALSE;
    depth_stencil.stencilTestEnable = VK_FALSE;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = 1;
    color_blend.pAttachments = &blend;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                             VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    if (fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info, nullptr,
                                     &pipeline) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateGraphicsPipelines failed";
        cleanup();
        return result;
    }
    result.pipeline_created = true;
    if (live != nullptr) {
        const std::vector<uint8_t> checksum_spirv(
            vultra::shaders::image_checksum.begin(),
            vultra::shaders::image_checksum.end());
        checksum_shader =
            device->CreateShaderModule(checksum_spirv.data(), checksum_spirv.size(),
                                       &error);
        checksum_source = device->CreateBuffer(
            draw.before.size(),
            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
        checksum_result = device->CreateBuffer(
            4 * sizeof(uint32_t),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
        if (live->reference != nullptr) {
            reference_source = device->CreateBuffer(
                draw.before.size(),
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
            reference_result = device->CreateBuffer(
                4 * sizeof(uint32_t),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
            checksum_readback_live = device->CreateBuffer(
                4 * sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
            reference_readback_live = device->CreateBuffer(
                4 * sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
            flag_readback_live = device->CreateBuffer(
                sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &error, true);
            if (reference_diff) {
                const uint64_t color_bytes =
                    static_cast<uint64_t>(draw.width) * draw.height * 4;
                color_diff_readback = device->CreateBuffer(
                    color_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                    &error, true);
                reference_diff_readback = device->CreateBuffer(
                    color_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                    &error, true);
            }
        }
        if (checksum_shader == VK_NULL_HANDLE ||
            checksum_source.buffer == VK_NULL_HANDLE ||
            checksum_result.buffer == VK_NULL_HANDLE ||
            (live->reference != nullptr &&
             (reference_source.buffer == VK_NULL_HANDLE ||
              reference_result.buffer == VK_NULL_HANDLE ||
              checksum_readback_live.mapped == nullptr ||
              reference_readback_live.mapped == nullptr ||
              flag_readback_live.mapped == nullptr ||
              (reference_diff &&
               (color_diff_readback.mapped == nullptr ||
                reference_diff_readback.mapped == nullptr))))) {
            result.outcome = "setup-failed";
            result.error = error.empty() ? "live checksum resource creation failed" : error;
            cleanup();
            return result;
        }
        VkDescriptorSetLayoutBinding checksum_bindings[2] = {};
        for (uint32_t i = 0; i < 2; ++i) {
            checksum_bindings[i].binding = i;
            checksum_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            checksum_bindings[i].descriptorCount = 1;
            checksum_bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo checksum_layout_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        checksum_layout_info.bindingCount = 2;
        checksum_layout_info.pBindings = checksum_bindings;
        VkPipelineLayoutCreateInfo checksum_pipeline_info{
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        checksum_pipeline_info.setLayoutCount = 1;
        checksum_pipeline_info.pSetLayouts = &checksum_layout;
        VkComputePipelineCreateInfo checksum_compute{
            VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        checksum_compute.stage.sType =
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        checksum_compute.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        checksum_compute.stage.module = checksum_shader;
        checksum_compute.stage.pName = "main";
        checksum_compute.layout = checksum_pipeline_layout;
        VkDescriptorPoolSize checksum_pool_size{};
        checksum_pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        checksum_pool_size.descriptorCount = 4;
        VkDescriptorPoolCreateInfo checksum_pool_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        checksum_pool_info.maxSets = 2;
        checksum_pool_info.poolSizeCount = 1;
        checksum_pool_info.pPoolSizes = &checksum_pool_size;
        VkDescriptorSetAllocateInfo checksum_alloc{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        checksum_alloc.descriptorPool = checksum_pool;
        checksum_alloc.descriptorSetCount = 1;
        checksum_alloc.pSetLayouts = &checksum_layout;
        if (fn.vkCreateDescriptorSetLayout(handle, &checksum_layout_info, nullptr,
                                           &checksum_layout) != VK_SUCCESS ||
            fn.vkCreatePipelineLayout(handle, &checksum_pipeline_info, nullptr,
                                      &checksum_pipeline_layout) != VK_SUCCESS) {
            result.outcome = "setup-failed";
            result.error = "live checksum pipeline layout setup failed";
            cleanup();
            return result;
        }
        checksum_compute.layout = checksum_pipeline_layout;
        if (fn.vkCreateComputePipelines(handle, VK_NULL_HANDLE, 1, &checksum_compute,
                                        nullptr, &checksum_pipeline) != VK_SUCCESS ||
            fn.vkCreateDescriptorPool(handle, &checksum_pool_info, nullptr,
                                      &checksum_pool) != VK_SUCCESS) {
            result.outcome = "setup-failed";
            result.error = "live checksum pipeline setup failed";
            cleanup();
            return result;
        }
        checksum_alloc.descriptorPool = checksum_pool;
        checksum_alloc.descriptorSetCount = 2;
        VkDescriptorSetLayout checksum_layouts[2] = {checksum_layout, checksum_layout};
        checksum_alloc.pSetLayouts = checksum_layouts;
        VkDescriptorSet checksum_sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        if (fn.vkAllocateDescriptorSets(handle, &checksum_alloc, checksum_sets) !=
            VK_SUCCESS) {
            result.outcome = "setup-failed";
            result.error = "live checksum descriptor allocation failed";
            cleanup();
            return result;
        }
        checksum_set = checksum_sets[0];
        reference_set = checksum_sets[1];
        VkDescriptorBufferInfo checksum_source_info{checksum_source.buffer, 0,
                                                    VK_WHOLE_SIZE};
        VkDescriptorBufferInfo checksum_result_info{checksum_result.buffer, 0,
                                                    4 * sizeof(uint32_t)};
        VkWriteDescriptorSet checksum_writes[2] = {};
        for (uint32_t i = 0; i < 2; ++i) {
            checksum_writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            checksum_writes[i].dstSet = checksum_set;
            checksum_writes[i].dstBinding = i;
            checksum_writes[i].descriptorCount = 1;
            checksum_writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        checksum_writes[0].pBufferInfo = &checksum_source_info;
        checksum_writes[1].pBufferInfo = &checksum_result_info;
        fn.vkUpdateDescriptorSets(handle, 2, checksum_writes, 0, nullptr);
        if (live->reference != nullptr) {
            VkDescriptorBufferInfo reference_source_info{reference_source.buffer, 0,
                                                         VK_WHOLE_SIZE};
            VkDescriptorBufferInfo reference_result_info{reference_result.buffer, 0,
                                                         4 * sizeof(uint32_t)};
            VkWriteDescriptorSet reference_writes[2] = {};
            for (uint32_t i = 0; i < 2; ++i) {
                reference_writes[i].sType =
                    VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                reference_writes[i].dstSet = reference_set;
                reference_writes[i].dstBinding = i;
                reference_writes[i].descriptorCount = 1;
                reference_writes[i].descriptorType =
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            }
            reference_writes[0].pBufferInfo = &reference_source_info;
            reference_writes[1].pBufferInfo = &reference_result_info;
            fn.vkUpdateDescriptorSets(handle, 2, reference_writes, 0, nullptr);
        }

        const std::vector<uint8_t> flag_spirv(vultra::shaders::image_flag.begin(),
                                              vultra::shaders::image_flag.end());
        flag_shader = device->CreateShaderModule(flag_spirv.data(), flag_spirv.size(),
                                                 &error);
        flag_result = device->CreateBuffer(
            sizeof(uint32_t),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &error);
        VkDescriptorSetLayoutBinding flag_bindings[2] = {};
        for (uint32_t i = 0; i < 2; ++i) {
            flag_bindings[i].binding = i;
            flag_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            flag_bindings[i].descriptorCount = 1;
            flag_bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo flag_layout_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        flag_layout_info.bindingCount = 2;
        flag_layout_info.pBindings = flag_bindings;
        VkPushConstantRange flag_range{};
        flag_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        flag_range.size = 4 * sizeof(uint32_t);
        VkPipelineLayoutCreateInfo flag_pipeline_info{
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        flag_pipeline_info.setLayoutCount = 1;
        flag_pipeline_info.pSetLayouts = &flag_layout;
        flag_pipeline_info.pushConstantRangeCount = 1;
        flag_pipeline_info.pPushConstantRanges = &flag_range;
        VkComputePipelineCreateInfo flag_compute{
            VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        flag_compute.stage.sType =
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        flag_compute.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        flag_compute.stage.module = flag_shader;
        flag_compute.stage.pName = "main";
        flag_compute.layout = flag_pipeline_layout;
        VkDescriptorPoolSize flag_pool_size{};
        flag_pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        flag_pool_size.descriptorCount = 2;
        VkDescriptorPoolCreateInfo flag_pool_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        flag_pool_info.maxSets = 1;
        flag_pool_info.poolSizeCount = 1;
        flag_pool_info.pPoolSizes = &flag_pool_size;
        VkDescriptorSetAllocateInfo flag_alloc{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        flag_alloc.descriptorPool = flag_pool;
        flag_alloc.descriptorSetCount = 1;
        flag_alloc.pSetLayouts = &flag_layout;
        if (flag_shader == VK_NULL_HANDLE || flag_result.buffer == VK_NULL_HANDLE ||
            fn.vkCreateDescriptorSetLayout(handle, &flag_layout_info, nullptr,
                                           &flag_layout) != VK_SUCCESS ||
            fn.vkCreatePipelineLayout(handle, &flag_pipeline_info, nullptr,
                                      &flag_pipeline_layout) != VK_SUCCESS) {
            result.outcome = "setup-failed";
            result.error = "live flag pipeline layout setup failed";
            cleanup();
            return result;
        }
        flag_compute.layout = flag_pipeline_layout;
        if (fn.vkCreateComputePipelines(handle, VK_NULL_HANDLE, 1, &flag_compute,
                                        nullptr, &flag_pipeline) != VK_SUCCESS ||
            fn.vkCreateDescriptorPool(handle, &flag_pool_info, nullptr,
                                      &flag_pool) != VK_SUCCESS) {
            result.outcome = "setup-failed";
            result.error = "live flag pipeline setup failed";
            cleanup();
            return result;
        }
        flag_alloc.descriptorPool = flag_pool;
        if (fn.vkAllocateDescriptorSets(handle, &flag_alloc, &flag_set) !=
            VK_SUCCESS) {
            result.outcome = "setup-failed";
            result.error = "live flag descriptor allocation failed";
            cleanup();
            return result;
        }
        VkDescriptorBufferInfo flag_sums_info{checksum_result.buffer, 0,
                                              4 * sizeof(uint32_t)};
        VkDescriptorBufferInfo flag_result_info{flag_result.buffer, 0,
                                                sizeof(uint32_t)};
        VkWriteDescriptorSet flag_writes[2] = {};
        for (uint32_t i = 0; i < 2; ++i) {
            flag_writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            flag_writes[i].dstSet = flag_set;
            flag_writes[i].dstBinding = i;
            flag_writes[i].descriptorCount = 1;
            flag_writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        flag_writes[0].pBufferInfo = &flag_sums_info;
        flag_writes[1].pBufferInfo = &flag_result_info;
        fn.vkUpdateDescriptorSets(handle, 2, flag_writes, 0, nullptr);
        if (live->reference != nullptr) {
            const std::vector<uint8_t> compare_spirv(
                vultra::shaders::image_flag_compare.begin(),
                vultra::shaders::image_flag_compare.end());
            compare_shader = device->CreateShaderModule(
                compare_spirv.data(), compare_spirv.size(), &error);
            VkDescriptorSetLayoutBinding compare_bindings[3] = {};
            for (uint32_t i = 0; i < 3; ++i) {
                compare_bindings[i].binding = i;
                compare_bindings[i].descriptorType =
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                compare_bindings[i].descriptorCount = 1;
                compare_bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            }
            VkDescriptorSetLayoutCreateInfo compare_layout_info{
                VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            compare_layout_info.bindingCount = 3;
            compare_layout_info.pBindings = compare_bindings;
            VkPipelineLayoutCreateInfo compare_pipeline_info{
                VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            compare_pipeline_info.setLayoutCount = 1;
            compare_pipeline_info.pSetLayouts = &compare_layout;
            VkComputePipelineCreateInfo compare_compute{
                VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            compare_compute.stage.sType =
                VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            compare_compute.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            compare_compute.stage.module = compare_shader;
            compare_compute.stage.pName = "main";
            compare_compute.layout = compare_pipeline_layout;
            VkDescriptorPoolSize compare_pool_size{};
            compare_pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            compare_pool_size.descriptorCount = 3;
            VkDescriptorPoolCreateInfo compare_pool_info{
                VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            compare_pool_info.maxSets = 1;
            compare_pool_info.poolSizeCount = 1;
            compare_pool_info.pPoolSizes = &compare_pool_size;
            VkDescriptorSetAllocateInfo compare_alloc{
                VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            compare_alloc.descriptorPool = compare_pool;
            compare_alloc.descriptorSetCount = 1;
            compare_alloc.pSetLayouts = &compare_layout;
            if (compare_shader == VK_NULL_HANDLE ||
                fn.vkCreateDescriptorSetLayout(handle, &compare_layout_info,
                                               nullptr, &compare_layout) !=
                    VK_SUCCESS ||
                fn.vkCreatePipelineLayout(handle, &compare_pipeline_info, nullptr,
                                          &compare_pipeline_layout) != VK_SUCCESS) {
                result.outcome = "setup-failed";
                result.error = "live reference compare layout setup failed";
                cleanup();
                return result;
            }
            compare_compute.layout = compare_pipeline_layout;
            if (fn.vkCreateComputePipelines(handle, VK_NULL_HANDLE, 1,
                                            &compare_compute, nullptr,
                                            &compare_pipeline) != VK_SUCCESS ||
                fn.vkCreateDescriptorPool(handle, &compare_pool_info, nullptr,
                                          &compare_pool) != VK_SUCCESS) {
                result.outcome = "setup-failed";
                result.error = "live reference compare pipeline setup failed";
                cleanup();
                return result;
            }
            compare_alloc.descriptorPool = compare_pool;
            if (fn.vkAllocateDescriptorSets(handle, &compare_alloc,
                                            &compare_set) != VK_SUCCESS) {
                result.outcome = "setup-failed";
                result.error = "live reference compare descriptor allocation failed";
                cleanup();
                return result;
            }
            VkDescriptorBufferInfo compare_a{checksum_result.buffer, 0,
                                             4 * sizeof(uint32_t)};
            VkDescriptorBufferInfo compare_b{reference_result.buffer, 0,
                                             4 * sizeof(uint32_t)};
            VkDescriptorBufferInfo compare_flag{flag_result.buffer, 0,
                                                sizeof(uint32_t)};
            VkWriteDescriptorSet compare_writes[3] = {};
            for (uint32_t i = 0; i < 3; ++i) {
                compare_writes[i].sType =
                    VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                compare_writes[i].dstSet = compare_set;
                compare_writes[i].dstBinding = i;
                compare_writes[i].descriptorCount = 1;
                compare_writes[i].descriptorType =
                    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            }
            compare_writes[0].pBufferInfo = &compare_a;
            compare_writes[1].pBufferInfo = &compare_b;
            compare_writes[2].pBufferInfo = &compare_flag;
            fn.vkUpdateDescriptorSets(handle, 3, compare_writes, 0, nullptr);
        }
    }
    VkCommandBuffer command = device->AllocateCommandBuffer(&error);
    VkFence fence = command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
    if (!command || !fence) {
        if (command) device->FreeCommandBuffer(command);
        if (fence) fn.vkDestroyFence(handle, fence, nullptr);
        result.outcome = "setup-failed";
        result.error = error.empty() ? "command buffer/fence creation failed" : error;
        cleanup();
        return result;
    }

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (fn.vkBeginCommandBuffer(command, &begin) != VK_SUCCESS) {
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        result.outcome = "failed";
        result.error = "depth background command buffer begin failed";
        cleanup();
        return result;
    }
    // Depth-background live path: color/depth imports are copied below.
    if (use_live_bundle) {
        VkImageMemoryBarrier bundle_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        bundle_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bundle_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bundle_barrier.image = live_bundle_image;
        bundle_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bundle_barrier.subresourceRange.levelCount = 1;
        bundle_barrier.subresourceRange.layerCount = 1;
        bundle_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        bundle_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        bundle_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &bundle_barrier);
        VkBufferImageCopy bundle_copy{};
        bundle_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bundle_copy.imageSubresource.layerCount = 1;
        bundle_copy.imageExtent = {live->bundle->width, live->bundle->height, 1};
        fn.vkCmdCopyImageToBuffer(command, live_bundle_image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  live_bundle_buffer.buffer, 1, &bundle_copy);
        VkBufferMemoryBarrier bundle_read{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        bundle_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bundle_read.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                                    VK_ACCESS_INDEX_READ_BIT |
                                    VK_ACCESS_UNIFORM_READ_BIT;
        bundle_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bundle_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bundle_read.buffer = live_bundle_buffer.buffer;
        bundle_read.offset = 0;
        bundle_read.size = static_cast<uint64_t>(live->bundle->width) *
                           live->bundle->height;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                0, 0, nullptr, 1, &bundle_read, 0, nullptr);
    }
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.image = color_image.image;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {draw.width, draw.height, 1};
    if (live != nullptr) {
        VkImageMemoryBarrier before_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        before_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        before_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        before_barrier.image = live_before_image;
        before_barrier.subresourceRange = barrier.subresourceRange;
        before_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        before_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        before_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &before_barrier);
        VkImageCopy image_copy{};
        image_copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        image_copy.srcSubresource.layerCount = 1;
        image_copy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        image_copy.dstSubresource.layerCount = 1;
        image_copy.extent = {draw.width, draw.height, 1};
        fn.vkCmdCopyImage(command, live_before_image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, color_image.image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &image_copy);
    } else {
        fn.vkCmdCopyBufferToImage(command, color_upload.buffer, color_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    }
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);

    barrier.image = texture_image.image;
    barrier.subresourceRange.levelCount = draw.texture_mips;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkDeviceSize texture_offset = 0;
    for (uint32_t mip = 0; mip < draw.texture_mips; ++mip) {
        const uint32_t mip_width = (std::max)(1u, draw.texture_width >> mip);
        const uint32_t mip_height = (std::max)(1u, draw.texture_height >> mip);
        VkBufferImageCopy mip_copy{};
        mip_copy.bufferOffset = texture_offset;
        mip_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        mip_copy.imageSubresource.mipLevel = mip;
        mip_copy.imageSubresource.layerCount = 1;
        mip_copy.imageExtent = {mip_width, mip_height, 1};
        fn.vkCmdCopyBufferToImage(command, texture_upload.buffer, texture_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &mip_copy);
        texture_offset += Bc3MipSize(mip_width, mip_height);
    }
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                            1, &barrier);

    // Depth-background live depth copy below.
    barrier.image = depth_image.image;
    barrier.subresourceRange.aspectMask =
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    if (live != nullptr) {
        VkImageMemoryBarrier depth_source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        depth_source.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        depth_source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        depth_source.image = live_depth_image;
        depth_source.subresourceRange = barrier.subresourceRange;
        depth_source.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        depth_source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        depth_source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &depth_source);
        VkImageCopy image_copy{};
        image_copy.srcSubresource.aspectMask =
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        image_copy.srcSubresource.layerCount = 1;
        image_copy.dstSubresource.aspectMask =
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        image_copy.dstSubresource.layerCount = 1;
        image_copy.extent = {draw.depth_width, draw.depth_height, 1};
        fn.vkCmdCopyImage(command, live_depth_image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_image.image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &image_copy);
    } else {
        VkBufferImageCopy depth_copy{};
        depth_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        depth_copy.imageSubresource.layerCount = 1;
        depth_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
        fn.vkCmdCopyBufferToImage(command, depth_upload.buffer, depth_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &depth_copy);
    }
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);

    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {draw.width, draw.height};
    fn.vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0,
                               1, &ubo_set, 0, nullptr);
    fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1,
                               1, &texture_set, 0, nullptr);
    VkBuffer vertex_handles[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkDeviceSize vertex_offsets[3] = {0, 0, 0};
    for (size_t i = 0; i < draw.vertex_bindings.size(); ++i) {
        vertex_handles[i] = use_live_bundle ? live_bundle_buffer.buffer
                                            : vertex_buffers[i].buffer;
        if (use_live_bundle) vertex_offsets[i] = live->bundle->vb_offset[i];
    }
    fn.vkCmdBindVertexBuffers(command, 0,
                              static_cast<uint32_t>(draw.vertex_bindings.size()),
                              vertex_handles, vertex_offsets);
    fn.vkCmdBindIndexBuffer(command,
                            use_live_bundle ? live_bundle_buffer.buffer
                                            : index_buffer.buffer,
                            use_live_bundle ? live->bundle->ib_offset : 0,
                            VK_INDEX_TYPE_UINT16);
    VkViewport viewport{draw.viewport_x, draw.viewport_y + draw.viewport_height,
                        draw.viewport_width, -draw.viewport_height, 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {draw.width, draw.height}};
    fn.vkCmdSetViewport(command, 0, 1, &viewport);
    fn.vkCmdSetScissor(command, 0, 1, &scissor);
    fn.vkCmdDrawIndexed(command, draw.index_count, 1, draw.start_index, draw.base_vertex, 0);
    fn.vkCmdEndRenderPass(command);
    VkMemoryBarrier to_transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_transfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_transfer, 0, nullptr,
                            0, nullptr);
    if (live != nullptr) {
        VkImageMemoryBarrier color_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        color_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        color_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        color_dst.image = live_color_image;
        color_dst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        color_dst.subresourceRange.levelCount = 1;
        color_dst.subresourceRange.layerCount = 1;
        color_dst.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        color_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        color_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &color_dst);
        VkImageCopy color_copy{};
        color_copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        color_copy.srcSubresource.layerCount = 1;
        color_copy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        color_copy.dstSubresource.layerCount = 1;
        color_copy.extent = {draw.width, draw.height, 1};
        fn.vkCmdCopyImage(command, color_image.image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, live_color_image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &color_copy);
        color_dst.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        color_dst.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        color_dst.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        color_dst.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &color_dst);

        fn.vkCmdFillBuffer(command, checksum_result.buffer, 0,
                           4 * sizeof(uint32_t), 0);
        VkBufferMemoryBarrier result_fill{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        result_fill.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        result_fill.dstAccessMask =
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        result_fill.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        result_fill.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        result_fill.buffer = checksum_result.buffer;
        result_fill.offset = 0;
        result_fill.size = 4 * sizeof(uint32_t);
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1,
                                &result_fill, 0, nullptr);
        fn.vkCmdCopyImageToBuffer(command, color_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  checksum_source.buffer, 1, &copy);
        VkBufferMemoryBarrier source_barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        source_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        source_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        source_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        source_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        source_barrier.buffer = checksum_source.buffer;
        source_barrier.offset = 0;
        source_barrier.size = VK_WHOLE_SIZE;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1,
                                &source_barrier, 0, nullptr);
        fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, checksum_pipeline);
        fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                   checksum_pipeline_layout, 0, 1, &checksum_set, 0,
                                   nullptr);
        fn.vkCmdDispatch(command, (draw.width * draw.height + 255) / 256, 1, 1);
        VkBufferMemoryBarrier sums_read{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        sums_read.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        sums_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        sums_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        sums_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        sums_read.buffer = checksum_result.buffer;
        sums_read.offset = 0;
        sums_read.size = 4 * sizeof(uint32_t);
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1,
                                &sums_read, 0, nullptr);
        if (live->reference != nullptr) {
            VkImageMemoryBarrier reference_barrier{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            reference_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_barrier.image = live_reference_image;
            reference_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            reference_barrier.subresourceRange.levelCount = 1;
            reference_barrier.subresourceRange.layerCount = 1;
            reference_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            reference_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            reference_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                                    0, nullptr, 1, &reference_barrier);
            VkBufferImageCopy reference_copy{};
            reference_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            reference_copy.imageSubresource.layerCount = 1;
            reference_copy.imageExtent = {draw.width, draw.height, 1};
            fn.vkCmdCopyImageToBuffer(command, live_reference_image,
                                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                      reference_source.buffer, 1, &reference_copy);
            VkBufferMemoryBarrier reference_source_barrier{
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            reference_source_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            reference_source_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            reference_source_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_source_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_source_barrier.buffer = reference_source.buffer;
            reference_source_barrier.offset = 0;
            reference_source_barrier.size = VK_WHOLE_SIZE;
            fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                                    nullptr, 1, &reference_source_barrier, 0, nullptr);
            fn.vkCmdFillBuffer(command, reference_result.buffer, 0,
                               4 * sizeof(uint32_t), 0);
            VkBufferMemoryBarrier reference_fill{
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            reference_fill.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            reference_fill.dstAccessMask =
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            reference_fill.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_fill.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_fill.buffer = reference_result.buffer;
            reference_fill.offset = 0;
            reference_fill.size = 4 * sizeof(uint32_t);
            fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                                    nullptr, 1, &reference_fill, 0, nullptr);
            fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                 checksum_pipeline);
            fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       checksum_pipeline_layout, 0, 1,
                                       &reference_set, 0, nullptr);
            fn.vkCmdDispatch(command, (draw.width * draw.height + 255) / 256, 1, 1);
            VkBufferMemoryBarrier reference_sums{
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            reference_sums.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            reference_sums.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            reference_sums.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_sums.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reference_sums.buffer = reference_result.buffer;
            reference_sums.offset = 0;
            reference_sums.size = 4 * sizeof(uint32_t);
            fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
                                    nullptr, 1, &reference_sums, 0, nullptr);
            fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                 compare_pipeline);
            fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       compare_pipeline_layout, 0, 1, &compare_set,
                                       0, nullptr);
            fn.vkCmdDispatch(command, 1, 1, 1);
        } else {
            fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                 flag_pipeline);
            fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                                       flag_pipeline_layout, 0, 1, &flag_set, 0,
                                       nullptr);
            fn.vkCmdPushConstants(command, flag_pipeline_layout,
                                  VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                  4 * sizeof(uint32_t), live->expected->values);
            fn.vkCmdDispatch(command, 1, 1, 1);
        }
        VkBufferMemoryBarrier flag_read{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        flag_read.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        flag_read.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        flag_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        flag_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        flag_read.buffer = flag_result.buffer;
        flag_read.offset = 0;
        flag_read.size = sizeof(uint32_t);
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                                &flag_read, 0, nullptr);
        VkImageMemoryBarrier flag_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        flag_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        flag_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        flag_dst.image = live_flag_image;
        flag_dst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        flag_dst.subresourceRange.levelCount = 1;
        flag_dst.subresourceRange.layerCount = 1;
        flag_dst.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        flag_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        flag_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &flag_dst);
        VkBufferImageCopy flag_copy{};
        flag_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        flag_copy.imageSubresource.layerCount = 1;
        flag_copy.imageExtent = {1, 1, 1};
        fn.vkCmdCopyBufferToImage(command, flag_result.buffer, live_flag_image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &flag_copy);
        flag_dst.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        flag_dst.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        flag_dst.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        flag_dst.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &flag_dst);
        VkImageMemoryBarrier release_before{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        release_before.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        release_before.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        release_before.image = live_before_image;
        release_before.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        release_before.subresourceRange.levelCount = 1;
        release_before.subresourceRange.layerCount = 1;
        release_before.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        release_before.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        release_before.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        release_before.dstAccessMask = 0;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &release_before);
        VkImageMemoryBarrier release_depth{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        release_depth.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        release_depth.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        release_depth.image = live_depth_image;
        release_depth.subresourceRange.aspectMask =
            VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        release_depth.subresourceRange.levelCount = 1;
        release_depth.subresourceRange.layerCount = 1;
        release_depth.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        release_depth.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        release_depth.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        release_depth.dstAccessMask = 0;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &release_depth);
        if (use_live_bundle) {
            VkImageMemoryBarrier release_bundle{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            release_bundle.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            release_bundle.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            release_bundle.image = live_bundle_image;
            release_bundle.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            release_bundle.subresourceRange.levelCount = 1;
            release_bundle.subresourceRange.layerCount = 1;
            release_bundle.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            release_bundle.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            release_bundle.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            release_bundle.dstAccessMask = 0;
            fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                                    0, nullptr, 1, &release_bundle);
        }
        if (live->reference != nullptr) {
            VkImageMemoryBarrier release_reference{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            release_reference.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            release_reference.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            release_reference.image = live_reference_image;
            release_reference.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            release_reference.subresourceRange.levelCount = 1;
            release_reference.subresourceRange.layerCount = 1;
            release_reference.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            release_reference.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            release_reference.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            release_reference.dstAccessMask = 0;
            fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                    VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                                    0, nullptr, 1, &release_reference);
        }
    } else {
        fn.vkCmdCopyImageToBuffer(command, color_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer,
                                  1, &copy);
    }
    if (fn.vkEndCommandBuffer(command) != VK_SUCCESS) {
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        result.outcome = "failed";
        result.error = "depth background command buffer end failed";
        cleanup();
        return result;
    }

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    VkDeviceMemory keyed_memories[5] = {};
    uint64_t acquire_keys[5] = {};
    uint32_t acquire_timeouts[5] = {5000, 5000, 5000, 5000, 5000};
    uint64_t release_keys[5] = {};
    uint32_t keyed_count = 0;
    VkWin32KeyedMutexAcquireReleaseInfoKHR keyed{
        VK_STRUCTURE_TYPE_WIN32_KEYED_MUTEX_ACQUIRE_RELEASE_INFO_KHR};
    if (live != nullptr) {
        keyed_memories[keyed_count] = live_color_memory;
        acquire_keys[keyed_count] = 0;
        release_keys[keyed_count] = 1;
        ++keyed_count;
        keyed_memories[keyed_count] = live_flag_memory;
        acquire_keys[keyed_count] = 0;
        release_keys[keyed_count] = 1;
        ++keyed_count;
        keyed_memories[keyed_count] = live_before_memory;
        acquire_keys[keyed_count] = 1;
        release_keys[keyed_count] = 0;
        ++keyed_count;
        if (use_live_bundle) {
            keyed_memories[keyed_count] = live_bundle_memory;
            acquire_keys[keyed_count] = 1;
            release_keys[keyed_count] = 0;
            ++keyed_count;
        }
        if (live->reference != nullptr) {
            keyed_memories[keyed_count] = live_reference_memory;
            acquire_keys[keyed_count] = 1;
            release_keys[keyed_count] = 0;
            ++keyed_count;
        }
        keyed.acquireCount = keyed_count;
        keyed.pAcquireSyncs = keyed_memories;
        keyed.pAcquireKeys = acquire_keys;
        keyed.pAcquireTimeouts = acquire_timeouts;
        keyed.releaseCount = keyed_count;
        keyed.pReleaseSyncs = keyed_memories;
        keyed.pReleaseKeys = release_keys;
        submit.pNext = &keyed;
    }
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    if (submit_result != VK_SUCCESS ||
        fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        // A keyed-mutex timeout or device loss may leave the submit in flight;
        // wait before reclaiming the fence, command buffer and imported images.
        fn.vkDeviceWaitIdle(handle);
        result.validation_error_count = instance->validation_error_count();
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        result.outcome = "failed";
        result.error = "depth background submit/wait failed";
        cleanup();
        return result;
    }
    if (live != nullptr && live->reference != nullptr) {
        VkCommandBuffer read_command = device->AllocateCommandBuffer(&error);
        VkFence read_fence =
            read_command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
        if (read_command != VK_NULL_HANDLE && read_fence != VK_NULL_HANDLE) {
            VkCommandBufferBeginInfo read_begin{
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            read_begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            fn.vkBeginCommandBuffer(read_command, &read_begin);
            VkBufferMemoryBarrier sum_barriers[3] = {};
            for (uint32_t i = 0; i < 3; ++i) {
                sum_barriers[i].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                sum_barriers[i].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                sum_barriers[i].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                sum_barriers[i].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                sum_barriers[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                sum_barriers[i].buffer =
                    i == 0 ? checksum_result.buffer
                           : (i == 1 ? reference_result.buffer : flag_result.buffer);
                sum_barriers[i].offset = 0;
                sum_barriers[i].size =
                    i == 2 ? sizeof(uint32_t) : 4 * sizeof(uint32_t);
            }
            fn.vkCmdPipelineBarrier(read_command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 3,
                                    sum_barriers, 0, nullptr);
            VkBufferCopy copy_live{0, 0, 4 * sizeof(uint32_t)};
            fn.vkCmdCopyBuffer(read_command, checksum_result.buffer,
                               checksum_readback_live.buffer, 1, &copy_live);
            fn.vkCmdCopyBuffer(read_command, reference_result.buffer,
                               reference_readback_live.buffer, 1, &copy_live);
            VkBufferCopy copy_flag{0, 0, sizeof(uint32_t)};
            fn.vkCmdCopyBuffer(read_command, flag_result.buffer,
                               flag_readback_live.buffer, 1, &copy_flag);
            if (reference_diff) {
                VkImageMemoryBarrier diff_source{
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                diff_source.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                diff_source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                diff_source.image = live_reference_image;
                diff_source.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                diff_source.subresourceRange.levelCount = 1;
                diff_source.subresourceRange.layerCount = 1;
                diff_source.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
                diff_source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                diff_source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                fn.vkCmdPipelineBarrier(read_command,
                                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                        nullptr, 0, nullptr, 1, &diff_source);
                VkBufferImageCopy diff_copy{};
                diff_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                diff_copy.imageSubresource.layerCount = 1;
                diff_copy.imageExtent = {draw.width, draw.height, 1};
                fn.vkCmdCopyImageToBuffer(read_command, color_image.image,
                                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                          color_diff_readback.buffer, 1,
                                          &diff_copy);
                fn.vkCmdCopyImageToBuffer(read_command, live_reference_image,
                                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                          reference_diff_readback.buffer, 1,
                                          &diff_copy);
                diff_source.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                diff_source.newLayout = VK_IMAGE_LAYOUT_GENERAL;
                diff_source.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                diff_source.dstAccessMask = 0;
                fn.vkCmdPipelineBarrier(read_command,
                                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                                        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                                        nullptr, 0, nullptr, 1, &diff_source);
            }
            const VkResult read_end_result = fn.vkEndCommandBuffer(read_command);
            VkSubmitInfo read_submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            read_submit.commandBufferCount = 1;
            read_submit.pCommandBuffers = &read_command;
            VkResult read_submit_result = VK_ERROR_UNKNOWN;
            VkResult read_wait_result = VK_ERROR_UNKNOWN;
            if (read_end_result == VK_SUCCESS) {
                read_submit_result =
                    fn.vkQueueSubmit(device->queue(), 1, &read_submit, read_fence);
                if (read_submit_result == VK_SUCCESS) {
                    read_wait_result = fn.vkWaitForFences(
                        handle, 1, &read_fence, VK_TRUE, UINT64_MAX);
                }
            }
            if (read_submit_result == VK_SUCCESS &&
                read_wait_result == VK_SUCCESS) {
                const uint32_t* live_sums =
                    static_cast<const uint32_t*>(checksum_readback_live.mapped);
                const uint32_t* reference_sums =
                    static_cast<const uint32_t*>(reference_readback_live.mapped);
                log::Write(log::Level::Info, "vulkan",
                           "live depth reference sums helper=" +
                               std::to_string(live_sums[0]) + "," +
                               std::to_string(live_sums[1]) + "," +
                               std::to_string(live_sums[2]) + "," +
                               std::to_string(live_sums[3]) + " reference=" +
                               std::to_string(reference_sums[0]) + "," +
                               std::to_string(reference_sums[1]) + "," +
                               std::to_string(reference_sums[2]) + "," +
                               std::to_string(reference_sums[3]));
                const uint32_t* flag_value =
                    static_cast<const uint32_t*>(flag_readback_live.mapped);
                log::Write(log::Level::Info, "vulkan",
                           "live depth reference flag_result=" +
                               std::to_string(*flag_value));
                if (reference_diff) {
                    const auto* color_bytes =
                        static_cast<const uint8_t*>(color_diff_readback.mapped);
                    const auto* reference_bytes =
                        static_cast<const uint8_t*>(reference_diff_readback.mapped);
                    const uint64_t pixel_count =
                        static_cast<uint64_t>(draw.width) * draw.height;
                    uint64_t mismatched_pixels = 0;
                    uint32_t max_delta = 0;
                    for (uint64_t i = 0; i < pixel_count; ++i) {
                        bool mismatch = false;
                        for (uint32_t c = 0; c < 4; ++c) {
                            const uint8_t a = color_bytes[i * 4 + c];
                            const uint8_t b = reference_bytes[i * 4 + c];
                            const uint32_t delta =
                                a > b ? static_cast<uint32_t>(a - b)
                                      : static_cast<uint32_t>(b - a);
                            if (delta != 0) mismatch = true;
                            if (delta > max_delta) max_delta = delta;
                        }
                        if (mismatch) ++mismatched_pixels;
                    }
                    log::Write(log::Level::Info, "vulkan",
                               "live depth reference pixel_diff mismatched=" +
                                   std::to_string(mismatched_pixels) +
                                   " max_delta=" + std::to_string(max_delta));
                }
            } else if (read_end_result != VK_SUCCESS ||
                       read_submit_result != VK_SUCCESS ||
                       read_wait_result != VK_SUCCESS) {
                fn.vkDeviceWaitIdle(handle);
            }
            fn.vkDestroyFence(handle, read_fence, nullptr);
            device->FreeCommandBuffer(read_command);
        } else {
            if (read_command != VK_NULL_HANDLE) device->FreeCommandBuffer(read_command);
            if (read_fence != VK_NULL_HANDLE) fn.vkDestroyFence(handle, read_fence, nullptr);
        }
    }
    result.render_ok = true;
    result.shared_texture_ok = live != nullptr;
    result.flag_texture_ok = live != nullptr;
    if (live != nullptr) {
        result.success = result.pipeline_created && result.render_ok;
        result.outcome = result.success ? "game-depth-background-live" : "failed";
        if (!result.success) {
            result.error = "live depth background render failed";
        }
        result.note =
            "20 Minutes Till Dawn live depth-tested background render. Shared "
            "before/color/flag textures and the live D3D11 KMT depth target are "
            "imported; the depth is transitioned from GENERAL and copied into the "
            "internal attachment. Captured BC3 mips, four VS CBs and three vertex "
            "streams are reused. The GPU checksum/flag shader decides whether the "
            "proxy may overwrite; content correctness is not read back.";
        device->FreeCommandBuffer(command);
        fn.vkDestroyFence(handle, fence, nullptr);
        cleanup();
        result.validation_error_count = instance->validation_error_count();
        return result;
    }
    result.reference_available = true;
    result.rtv_changed = draw.before != draw.after;
    result.comparison_ran = true;
    result.reference_checksum = HashBytes(draw.after);
    const std::vector<uint8_t> rendered(
        static_cast<const uint8_t*>(readback.mapped),
        static_cast<const uint8_t*>(readback.mapped) + draw.after.size());
    result.rendered_checksum = HashBytes(rendered);
    result.rendered_pixels = rendered;
    const CapturedDrawPixelComparison comparison =
        CompareCapturedDrawPixels(draw.after, rendered);
    result.max_delta = comparison.max_delta;
    result.mismatched_pixels = comparison.mismatched_pixels;
    result.pixels_match = comparison.exact;
    result.validation_error_count = instance->validation_error_count();
    result.validation_clean = !validation || result.validation_error_count == 0;
    result.control_detected = control && !comparison.exact;
    result.negative_control_detected = control && !comparison.exact;
    if (control) {
        result.success = result.pipeline_created && result.render_ok &&
                         result.comparison_ran && result.control_detected;
        result.outcome = result.success ? "control-detected" : "control-failed";
        if (!result.success) {
            result.error = "depth background negative control did not change the output";
        }
    } else {
        result.success = result.pipeline_created && result.render_ok &&
                         result.pixels_match;
        result.outcome = result.success ? "game-depth-background-replayed" : "failed";
        if (!result.success) {
            result.error = "depth background replay did not match the captured RTV";
        }
    }
    result.note =
        "20 Minutes Till Dawn depth-tested background replay. The captured vs_4_0/"
        "ps_4_0 were hand-translated in depth_background.vert/frag; the replay repacks "
        "the depth aspect of the captured D32_FLOAT_S8X24 target into a tight 4-byte "
        "plane (the stencil/padding word is not read as depth), uploads the BC3 mip "
        "chain, four VS CBs and three vertex streams, then runs the draw with GREATER_EQUAL depth "
        "testing, no depth writes and ONE/INV_SRC_ALPHA blending. The single-sample RTV "
        "is compared with the captured after image; the replay does not read the depth "
        "attachment back, so the no-write claim comes from the pipeline state and the "
        "captured depth before/after checksums. One draw only.";
    if (control) {
        result.note +=
            " Negative control: a magenta pixel shader replaces the captured PS; a nonzero "
            "delta is expected.";
    }
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    cleanup();
    result.validation_error_count = instance->validation_error_count();
    return result;
}

CapturedDrawReplayResult RunCapturedDepthBackgroundReplay(
    const std::string& capture_dir, bool validation, bool control, int gpu_index) {
    return RunCapturedDepthBackgroundReplay(capture_dir, validation, control,
                                             gpu_index, nullptr);
}

CapturedDrawReplayResult RunCapturedAtlasTextReplay(const std::string& capture_dir,
                                                    bool validation, bool control,
                                                    int gpu_index, bool perturb_srv1) {
    CapturedDrawReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "game-atlas-text-replay";
    result.validation_requested = validation;
    result.control = control;
    result.perturb_texture = perturb_srv1;

    CapturedAtlasTextDraw draw;
    std::string error;
    if (!LoadCapturedAtlasTextDraw(capture_dir, &draw, &error)) {
        result.outcome = "unsupported-capture";
        result.error = error;
        return result;
    }
    result.draw_index = draw.draw_index;
    result.draw_type = "DrawIndexed";
    result.index_count = draw.index_count;
    result.width = draw.width;
    result.height = draw.height;
    result.rtv_samples = draw.rtv_samples;
    result.format = "R8G8B8A8_UNORM";
    result.vs_dxbc_hash = draw.vs_hash;
    result.ps_dxbc_hash = draw.ps_hash;
    if (draw.vs_hash != "0x330ecd09407e1d6d" ||
        draw.ps_hash != "0xc0e1e2447ccea77e") {
        result.outcome = "unsupported-shaders";
        result.error = "captured VS/PS hashes do not match the two-texture UI pair";
        return result;
    }
    if (perturb_srv1) {
        std::fill(draw.textures[1].chain.begin(), draw.textures[1].chain.end(),
                  uint8_t{0});
    }

    const std::vector<uint8_t> vs_spirv(vultra::shaders::ui_atlas_vert.begin(),
                                        vultra::shaders::ui_atlas_vert.end());
    const std::vector<uint8_t> ps_spirv =
        control ? std::vector<uint8_t>(vultra::shaders::ui_atlas_control_frag.begin(),
                                       vultra::shaders::ui_atlas_control_frag.end())
                : std::vector<uint8_t>(vultra::shaders::ui_atlas_frag.begin(),
                                       vultra::shaders::ui_atlas_frag.end());
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));

    vk::Loader loader;
    if (!loader.Initialize(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, &error);
    if (!instance) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_error_count = instance->validation_error_count();
    result.validation_note = std::string(instance->validation_note());
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = SelectReplayGpu(gpus, gpu_index, &error);
    if (selected == nullptr) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.vulkan_gpu = selected->name;
    auto device = vk::Device::Create(loader, *selected, validation, &error);
    if (!device) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();

    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule ps = VK_NULL_HANDLE;
    vk::ImageAllocation color_image;
    std::array<vk::ImageAllocation, 2> texture_images;
    vk::ImageAllocation depth_image;
    vk::BufferAllocation color_upload;
    std::array<vk::BufferAllocation, 2> texture_uploads;
    vk::BufferAllocation depth_upload;
    vk::BufferAllocation readback;
    vk::BufferAllocation vertex_buffer;
    std::array<vk::BufferAllocation, 4> uniform_buffers;
    vk::BufferAllocation index_buffer;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout ubo_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout texture_layout = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkDescriptorSet ubo_set = VK_NULL_HANDLE;
    VkDescriptorSet texture_set = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    const auto cleanup = [&]() {
        if (pipeline != VK_NULL_HANDLE) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (framebuffer != VK_NULL_HANDLE) {
            fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        }
        if (render_pass != VK_NULL_HANDLE) {
            fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        }
        if (pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        }
        if (descriptor_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, descriptor_pool, nullptr);
        }
        if (texture_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, texture_layout, nullptr);
        }
        if (ubo_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, ubo_layout, nullptr);
        }
        if (sampler != VK_NULL_HANDLE) fn.vkDestroySampler(handle, sampler, nullptr);
        device->DestroyImage(color_image);
        for (auto& image : texture_images) device->DestroyImage(image);
        device->DestroyImage(depth_image);
        device->DestroyBuffer(color_upload);
        for (auto& buffer : texture_uploads) device->DestroyBuffer(buffer);
        device->DestroyBuffer(depth_upload);
        device->DestroyBuffer(readback);
        device->DestroyBuffer(vertex_buffer);
        for (auto& buffer : uniform_buffers) device->DestroyBuffer(buffer);
        device->DestroyBuffer(index_buffer);
        if (vs != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, ps, nullptr);
    };

    vs = device->CreateShaderModule(vs_spirv.data(), vs_spirv.size(), &error);
    ps = device->CreateShaderModule(ps_spirv.data(), ps_spirv.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "atlas text shader module creation failed" : error;
        cleanup();
        return result;
    }

    color_image = device->CreateImage2D(
        draw.width, draw.height, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    texture_images[0] = device->CreateImage2D(
        draw.textures[0].width, draw.textures[0].height, VK_FORMAT_R8_UNORM,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    texture_images[1] = device->CreateImage2D(
        draw.textures[1].width, draw.textures[1].height, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    depth_image = device->CreateImage2D(
        draw.depth_width, draw.depth_height, VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, &error);
    color_upload = device->CreateBuffer(
        draw.before.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    for (size_t i = 0; i < 2; ++i) {
        texture_uploads[i] = device->CreateBuffer(
            draw.textures[i].chain.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    const std::vector<uint8_t> depth_data =
        PackDepthAspect(draw.depth_format, draw.depth_width, draw.depth_height,
                        draw.depth_before);
    if (depth_data.empty()) {
        result.outcome = "setup-failed";
        result.error = "captured depth aspect could not be packed";
        cleanup();
        return result;
    }
    depth_upload = device->CreateBuffer(
        depth_data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    readback = device->CreateBuffer(
        draw.after.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    vertex_buffer = device->CreateBuffer(
        draw.vertex_binding.data.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    for (size_t i = 0; i < 4; ++i) {
        uniform_buffers[i] = device->CreateBuffer(
            draw.constant_buffers[i].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    index_buffer = device->CreateBuffer(
        draw.index_data.size(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    bool resources_ok = color_image.image && depth_image.image && color_upload.buffer &&
                        depth_upload.buffer && readback.buffer && vertex_buffer.buffer &&
                        index_buffer.buffer;
    for (const auto& image : texture_images) resources_ok = resources_ok && image.image;
    for (const auto& buffer : texture_uploads) resources_ok = resources_ok && buffer.buffer;
    for (const auto& buffer : uniform_buffers) resources_ok = resources_ok && buffer.buffer;
    if (!resources_ok) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "atlas text resource creation failed" : error;
        cleanup();
        return result;
    }
    std::memcpy(color_upload.mapped, draw.before.data(), draw.before.size());
    for (size_t i = 0; i < 2; ++i) {
        std::memcpy(texture_uploads[i].mapped, draw.textures[i].chain.data(),
                    draw.textures[i].chain.size());
    }
    std::memcpy(depth_upload.mapped, depth_data.data(), depth_data.size());
    std::memcpy(vertex_buffer.mapped, draw.vertex_binding.data.data(),
                draw.vertex_binding.data.size());
    for (size_t i = 0; i < 4; ++i) {
        std::memcpy(uniform_buffers[i].mapped, draw.constant_buffers[i].data(),
                    draw.constant_buffers[i].size());
    }
    std::memcpy(index_buffer.mapped, draw.index_data.data(), draw.index_data.size());

    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter =
        (draw.sampler_filter & 0x04) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sampler_info.minFilter =
        (draw.sampler_filter & 0x10) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sampler_info.mipmapMode = (draw.sampler_filter & 0x01)
                                  ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                  : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = ToVkAddress(draw.address_u);
    sampler_info.addressModeV = ToVkAddress(draw.address_v);
    sampler_info.addressModeW = ToVkAddress(draw.address_w);
    sampler_info.minLod = 0.0f;
    sampler_info.maxLod = 0.0f;
    if (fn.vkCreateSampler(handle, &sampler_info, nullptr, &sampler) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateSampler failed";
        cleanup();
        return result;
    }

    VkDescriptorSetLayoutBinding ubo_bindings[4] = {};
    for (uint32_t i = 0; i < 4; ++i) {
        ubo_bindings[i].binding = i;
        ubo_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        ubo_bindings[i].descriptorCount = 1;
        ubo_bindings[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    }
    VkDescriptorSetLayoutCreateInfo ubo_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ubo_layout_info.bindingCount = 4;
    ubo_layout_info.pBindings = ubo_bindings;
    if (fn.vkCreateDescriptorSetLayout(handle, &ubo_layout_info, nullptr, &ubo_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorSetLayout (UBO) failed";
        cleanup();
        return result;
    }
    VkDescriptorSetLayoutBinding texture_bindings[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
        texture_bindings[i].binding = i;
        texture_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        texture_bindings[i].descriptorCount = 1;
        texture_bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo texture_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    texture_layout_info.bindingCount = 2;
    texture_layout_info.pBindings = texture_bindings;
    if (fn.vkCreateDescriptorSetLayout(handle, &texture_layout_info, nullptr,
                                       &texture_layout) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorSetLayout (texture) failed";
        cleanup();
        return result;
    }
    const VkDescriptorSetLayout set_layouts[2] = {ubo_layout, texture_layout};
    VkPipelineLayoutCreateInfo pipeline_layout_info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 2;
    pipeline_layout_info.pSetLayouts = set_layouts;
    if (fn.vkCreatePipelineLayout(handle, &pipeline_layout_info, nullptr, &pipeline_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreatePipelineLayout failed";
        cleanup();
        return result;
    }
    VkDescriptorPoolSize pool_sizes[2] = {};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    pool_sizes[0].descriptorCount = 4;
    pool_sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_sizes[1].descriptorCount = 2;
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 2;
    pool_info.poolSizeCount = 2;
    pool_info.pPoolSizes = pool_sizes;
    if (fn.vkCreateDescriptorPool(handle, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorPool failed";
        cleanup();
        return result;
    }
    VkDescriptorSetAllocateInfo allocate_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate_info.descriptorPool = descriptor_pool;
    allocate_info.descriptorSetCount = 2;
    allocate_info.pSetLayouts = set_layouts;
    VkDescriptorSet sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    if (fn.vkAllocateDescriptorSets(handle, &allocate_info, sets) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkAllocateDescriptorSets failed";
        cleanup();
        return result;
    }
    ubo_set = sets[0];
    texture_set = sets[1];
    VkDescriptorBufferInfo buffer_infos[4] = {};
    VkWriteDescriptorSet writes[6] = {};
    for (uint32_t i = 0; i < 4; ++i) {
        buffer_infos[i] = {uniform_buffers[i].buffer, 0, draw.constant_buffers[i].size()};
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = ubo_set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[i].pBufferInfo = &buffer_infos[i];
    }
    VkDescriptorImageInfo image_infos[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
        image_infos[i].sampler = sampler;
        image_infos[i].imageView = texture_images[i].view;
        image_infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        writes[4 + i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[4 + i].dstSet = texture_set;
        writes[4 + i].dstBinding = i;
        writes[4 + i].descriptorCount = 1;
        writes[4 + i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[4 + i].pImageInfo = &image_infos[i];
    }
    fn.vkUpdateDescriptorSets(handle, 6, writes, 0, nullptr);

    VkAttachmentDescription attachments[2] = {};
    attachments[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    attachments[1].format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference color_reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_reference{
        1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_reference;
    subpass.pDepthStencilAttachment = &depth_reference;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = 2;
    render_pass_info.pAttachments = attachments;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    if (fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateRenderPass failed";
        cleanup();
        return result;
    }
    const VkImageView framebuffer_views[2] = {color_image.view, depth_image.view};
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 2;
    framebuffer_info.pAttachments = framebuffer_views;
    framebuffer_info.width = draw.width;
    framebuffer_info.height = draw.height;
    framebuffer_info.layers = 1;
    if (fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateFramebuffer failed";
        cleanup();
        return result;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    VkVertexInputBindingDescription vertex_binding{draw.vertex_binding.slot,
                                                   draw.vertex_binding.stride,
                                                   VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 4> attributes{};
    for (size_t i = 0; i < draw.attributes.size(); ++i) {
        VkFormat attribute_format = VK_FORMAT_UNDEFINED;
        if (!ToVkVertexFormat(draw.attributes[i].format, draw.attributes[i].location,
                              &attribute_format)) {
            result.outcome = "unsupported-capture";
            result.error = "captured vertex format is not supported";
            cleanup();
            return result;
        }
        attributes[i] = {draw.attributes[i].location, draw.attributes[i].slot,
                         attribute_format, draw.attributes[i].offset};
    }
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &vertex_binding;
    vertex_input.vertexAttributeDescriptionCount =
        static_cast<uint32_t>(draw.attributes.size());
    vertex_input.pVertexAttributeDescriptions = attributes.data();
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
    rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth_stencil{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_FALSE;
    depth_stencil.depthCompareOp = draw.depth_func == 8 ? VK_COMPARE_OP_ALWAYS
                                                        : VK_COMPARE_OP_GREATER_OR_EQUAL;
    depth_stencil.depthBoundsTestEnable = VK_FALSE;
    depth_stencil.stencilTestEnable = VK_TRUE;
    depth_stencil.front.failOp = VK_STENCIL_OP_KEEP;
    depth_stencil.front.passOp = VK_STENCIL_OP_KEEP;
    depth_stencil.front.depthFailOp = VK_STENCIL_OP_KEEP;
    depth_stencil.front.compareOp = VK_COMPARE_OP_ALWAYS;
    depth_stencil.front.compareMask = 0xFF;
    depth_stencil.front.writeMask = 0xFF;
    depth_stencil.front.reference = 0;
    depth_stencil.back = depth_stencil.front;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = 1;
    color_blend.pAttachments = &blend;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                             VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    if (fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info, nullptr,
                                     &pipeline) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateGraphicsPipelines failed";
        cleanup();
        return result;
    }
    result.pipeline_created = true;

    VkCommandBuffer command = device->AllocateCommandBuffer(&error);
    VkFence fence = command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
    if (!command || !fence) {
        if (command) device->FreeCommandBuffer(command);
        if (fence) fn.vkDestroyFence(handle, fence, nullptr);
        result.outcome = "setup-failed";
        result.error = error.empty() ? "command buffer/fence creation failed" : error;
        cleanup();
        return result;
    }

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.image = color_image.image;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {draw.width, draw.height, 1};
    fn.vkCmdCopyBufferToImage(command, color_upload.buffer, color_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr,
                            0, nullptr, 1, &barrier);

    for (uint32_t texture_index = 0; texture_index < 2; ++texture_index) {
        const auto& texture = draw.textures[texture_index];
        barrier.image = texture_images[texture_index].image;
        barrier.subresourceRange.levelCount = texture.mips;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                1, &barrier);
        VkDeviceSize offset = 0;
        for (uint32_t mip = 0; mip < texture.mips; ++mip) {
            const uint32_t mip_width = (std::max)(1u, texture.width >> mip);
            const uint32_t mip_height = (std::max)(1u, texture.height >> mip);
            VkBufferImageCopy mip_copy{};
            mip_copy.bufferOffset = offset;
            mip_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            mip_copy.imageSubresource.mipLevel = mip;
            mip_copy.imageSubresource.layerCount = 1;
            mip_copy.imageExtent = {mip_width, mip_height, 1};
            fn.vkCmdCopyBufferToImage(command, texture_uploads[texture_index].buffer,
                                      texture_images[texture_index].image,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &mip_copy);
            offset += LinearMipSize(texture.format, mip_width, mip_height);
        }
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &barrier);
    }

    barrier.image = depth_image.image;
    barrier.subresourceRange.aspectMask =
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy depth_copy{};
    depth_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    depth_copy.imageSubresource.layerCount = 1;
    depth_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
    fn.vkCmdCopyBufferToImage(command, depth_upload.buffer, depth_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &depth_copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);

    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {draw.width, draw.height};
    fn.vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0,
                               1, &ubo_set, 0, nullptr);
    fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1,
                               1, &texture_set, 0, nullptr);
    VkDeviceSize vertex_offset = 0;
    fn.vkCmdBindVertexBuffers(command, 0, 1, &vertex_buffer.buffer, &vertex_offset);
    fn.vkCmdBindIndexBuffer(command, index_buffer.buffer, 0, VK_INDEX_TYPE_UINT16);
    VkViewport viewport{draw.viewport_x, draw.viewport_y + draw.viewport_height,
                        draw.viewport_width, -draw.viewport_height, 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {draw.width, draw.height}};
    fn.vkCmdSetViewport(command, 0, 1, &viewport);
    fn.vkCmdSetScissor(command, 0, 1, &scissor);
    fn.vkCmdDrawIndexed(command, draw.index_count, 1, draw.start_index, draw.base_vertex, 0);
    fn.vkCmdEndRenderPass(command);
    VkMemoryBarrier to_transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_transfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_transfer, 0, nullptr,
                            0, nullptr);
    fn.vkCmdCopyImageToBuffer(command, color_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1,
                              &copy);
    fn.vkEndCommandBuffer(command);

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    if (submit_result != VK_SUCCESS ||
        fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        result.outcome = "failed";
        result.error = "atlas text submit/wait failed";
        cleanup();
        return result;
    }
    result.render_ok = true;
    result.reference_available = true;
    result.rtv_changed = draw.before != draw.after;
    result.comparison_ran = true;
    result.reference_checksum = HashBytes(draw.after);
    const std::vector<uint8_t> rendered(
        static_cast<const uint8_t*>(readback.mapped),
        static_cast<const uint8_t*>(readback.mapped) + draw.after.size());
    result.rendered_checksum = HashBytes(rendered);
    result.rendered_pixels = rendered;
    const CapturedDrawPixelComparison comparison =
        CompareCapturedDrawPixels(draw.after, rendered);
    result.max_delta = comparison.max_delta;
    result.mismatched_pixels = comparison.mismatched_pixels;
    result.pixels_match = comparison.exact;
    result.control_detected = control && !comparison.exact;
    result.negative_control_detected = control && !comparison.exact;
    if (control) {
        result.success = result.pipeline_created && result.render_ok &&
                         result.comparison_ran && result.control_detected;
        result.outcome = result.success ? "control-detected" : "control-failed";
        if (!result.success) {
            result.error = "atlas text negative control did not change the output";
        }
    } else if (perturb_srv1) {
        result.perturbation_detected = result.pipeline_created && result.render_ok &&
                                       result.comparison_ran && !comparison.exact;
        result.success = result.perturbation_detected;
        result.outcome = result.success ? "perturbation-detected" : "perturbation-failed";
        if (!result.success) {
            result.error = "zeroing the second SRV did not change the output";
        }
    } else {
        result.success = result.pipeline_created && result.render_ok &&
                         result.pixels_match;
        result.outcome = result.success ? "game-atlas-text-replayed" : "failed";
        if (!result.success) {
            result.error = "atlas text replay did not match the captured RTV";
        }
    }
    result.note =
        "20 Minutes Till Dawn two-SRV UI text replay. The captured vs_4_0/ps_4_0 "
        "were hand-translated in ui_atlas.vert/frag; the replay uploads both captured "
        "PS SRVs (1024x1024 A8 atlas at t0 and solid-white 4x4 RGBA8 texture at t1), "
        "four VS CBs, the 60-byte vertex stream and a repacked D32_FLOAT_S8X24 depth "
        "plane (stencil/padding is not read as depth), using the captured slot-0 sampler "
        "address modes for both textures, then runs "
        "the draw with the captured depth compare, ALWAYS/KEEP stencil state, no depth "
        "writes and SRC_ALPHA/INV_SRC_ALPHA blending. The single-sample RTV is compared with the "
        "captured after image; this covers an additional-SRV draw, not a general "
        "two-texture translator. One draw only.";
    if (control) {
        result.note +=
            " Negative control: a magenta pixel shader replaces the captured PS; a "
            "nonzero delta is expected.";
    }
    if (perturb_srv1) {
        result.note +=
            " SRV1 perturbation: the captured t1 chain is zeroed while the normal PS "
            "runs; a nonzero delta proves the second SRV is consumed.";
    }
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    cleanup();
    result.validation_error_count = instance->validation_error_count();
    return result;
}

CapturedDrawReplayResult RunCapturedAtlyssPreviewReplay(const std::string& capture_dir,
                                                         bool validation, bool control,
                                                         int gpu_index) {
    CapturedDrawReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "game-atlyss-preview-replay";
    result.validation_requested = validation;
    result.control = control;

    CapturedAtlyssPreviewDraw draw;
    std::string error;
    if (!LoadCapturedAtlyssPreviewDraw(capture_dir, &draw, &error)) {
        result.outcome = "unsupported-capture";
        result.error = error;
        return result;
    }
    result.draw_index = draw.draw_index;
    result.draw_type = "DrawIndexed";
    result.index_count = draw.index_count;
    result.width = draw.width;
    result.height = draw.height;
    result.rtv_samples = draw.rtv_samples;
    result.format = "R8G8B8A8_UNORM";
    result.vs_dxbc_hash = draw.vs_hash;
    result.ps_dxbc_hash = draw.ps_hash;
    if (draw.vs_hash != "0xac94ec8c5c0ad3a0" ||
        draw.ps_hash != "0xdf385a048ecae266") {
        result.outcome = "unsupported-shaders";
        result.error = "captured VS/PS hashes do not match the ATLYSS preview pair";
        return result;
    }

    const std::vector<uint8_t> vs_spirv(vultra::shaders::atlyss_preview_vert.begin(),
                                        vultra::shaders::atlyss_preview_vert.end());
    const std::vector<uint8_t> ps_spirv =
        control ? std::vector<uint8_t>(vultra::shaders::atlyss_preview_control_frag.begin(),
                                       vultra::shaders::atlyss_preview_control_frag.end())
                : std::vector<uint8_t>(vultra::shaders::atlyss_preview_frag.begin(),
                                       vultra::shaders::atlyss_preview_frag.end());
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));

    vk::Loader loader;
    if (!loader.Initialize(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, &error);
    if (!instance) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_error_count = instance->validation_error_count();
    result.validation_note = std::string(instance->validation_note());
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = SelectReplayGpu(gpus, gpu_index, &error);
    if (selected == nullptr) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.vulkan_gpu = selected->name;
    auto device = vk::Device::Create(loader, *selected, validation, &error);
    if (!device) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();

    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule ps = VK_NULL_HANDLE;
    vk::ImageAllocation color_image;
    vk::ImageAllocation texture_image;
    vk::ImageAllocation depth_image;
    vk::BufferAllocation color_upload;
    vk::BufferAllocation texture_upload;
    vk::BufferAllocation depth_upload;
    vk::BufferAllocation readback;
    std::array<vk::BufferAllocation, 2> vertex_buffers;
    std::array<vk::BufferAllocation, 9> uniform_buffers;
    vk::BufferAllocation index_buffer;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout ubo_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout texture_layout = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkDescriptorSet ubo_set = VK_NULL_HANDLE;
    VkDescriptorSet texture_set = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    const auto cleanup = [&]() {
        if (pipeline != VK_NULL_HANDLE) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (framebuffer != VK_NULL_HANDLE) {
            fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        }
        if (render_pass != VK_NULL_HANDLE) {
            fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        }
        if (pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        }
        if (descriptor_pool != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorPool(handle, descriptor_pool, nullptr);
        }
        if (texture_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, texture_layout, nullptr);
        }
        if (ubo_layout != VK_NULL_HANDLE) {
            fn.vkDestroyDescriptorSetLayout(handle, ubo_layout, nullptr);
        }
        if (sampler != VK_NULL_HANDLE) fn.vkDestroySampler(handle, sampler, nullptr);
        device->DestroyImage(color_image);
        device->DestroyImage(texture_image);
        device->DestroyImage(depth_image);
        device->DestroyBuffer(color_upload);
        device->DestroyBuffer(texture_upload);
        device->DestroyBuffer(depth_upload);
        device->DestroyBuffer(readback);
        for (auto& buffer : vertex_buffers) device->DestroyBuffer(buffer);
        for (auto& buffer : uniform_buffers) device->DestroyBuffer(buffer);
        device->DestroyBuffer(index_buffer);
        if (vs != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, ps, nullptr);
    };

    vs = device->CreateShaderModule(vs_spirv.data(), vs_spirv.size(), &error);
    ps = device->CreateShaderModule(ps_spirv.data(), ps_spirv.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "ATLYSS preview shader module creation failed" : error;
        cleanup();
        return result;
    }

    color_image = device->CreateImage2D(
        draw.width, draw.height, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    texture_image = device->CreateImage2D(
        draw.texture.width, draw.texture.height, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, &error);
    depth_image = device->CreateImage2D(
        draw.depth_width, draw.depth_height, VK_FORMAT_D16_UNORM,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT, &error);
    color_upload = device->CreateBuffer(
        draw.before.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    texture_upload = device->CreateBuffer(
        draw.texture.chain.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    const std::vector<uint8_t> depth_data =
        PackDepthAspect(draw.depth_format, draw.depth_width, draw.depth_height,
                        draw.depth_before);
    if (depth_data.empty()) {
        result.outcome = "setup-failed";
        result.error = "captured ATLYSS preview depth aspect could not be packed";
        cleanup();
        return result;
    }
    depth_upload = device->CreateBuffer(
        depth_data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    readback = device->CreateBuffer(
        draw.after.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    for (size_t i = 0; i < draw.vertex_bindings.size(); ++i) {
        vertex_buffers[i] = device->CreateBuffer(
            draw.vertex_bindings[i].data.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    for (size_t i = 0; i < 6; ++i) {
        uniform_buffers[i] = device->CreateBuffer(
            draw.vs_cbs[i].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    for (size_t i = 0; i < 3; ++i) {
        uniform_buffers[6 + i] = device->CreateBuffer(
            draw.ps_cbs[i].size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
    }
    index_buffer = device->CreateBuffer(
        draw.index_data.size(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    bool resources_ok = color_image.image && texture_image.image && depth_image.image &&
                        color_upload.buffer && texture_upload.buffer &&
                        depth_upload.buffer && readback.buffer && index_buffer.buffer;
    for (const auto& buffer : vertex_buffers) resources_ok = resources_ok && buffer.buffer;
    for (const auto& buffer : uniform_buffers) resources_ok = resources_ok && buffer.buffer;
    if (!resources_ok) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "ATLYSS preview resource creation failed" : error;
        cleanup();
        return result;
    }
    std::memcpy(color_upload.mapped, draw.before.data(), draw.before.size());
    std::memcpy(texture_upload.mapped, draw.texture.chain.data(),
                draw.texture.chain.size());
    std::memcpy(depth_upload.mapped, depth_data.data(), depth_data.size());
    for (size_t i = 0; i < draw.vertex_bindings.size(); ++i) {
        std::memcpy(vertex_buffers[i].mapped, draw.vertex_bindings[i].data.data(),
                    draw.vertex_bindings[i].data.size());
    }
    for (size_t i = 0; i < 6; ++i) {
        std::memcpy(uniform_buffers[i].mapped, draw.vs_cbs[i].data(),
                    draw.vs_cbs[i].size());
    }
    for (size_t i = 0; i < 3; ++i) {
        std::memcpy(uniform_buffers[6 + i].mapped, draw.ps_cbs[i].data(),
                    draw.ps_cbs[i].size());
    }
    std::memcpy(index_buffer.mapped, draw.index_data.data(), draw.index_data.size());

    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter =
        (draw.sampler_filter & 0x04) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sampler_info.minFilter =
        (draw.sampler_filter & 0x10) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sampler_info.mipmapMode = (draw.sampler_filter & 0x01)
                                  ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                  : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = ToVkAddress(draw.address_u);
    sampler_info.addressModeV = ToVkAddress(draw.address_v);
    sampler_info.addressModeW = ToVkAddress(draw.address_w);
    sampler_info.minLod = 0.0f;
    sampler_info.maxLod = 0.0f;
    if (fn.vkCreateSampler(handle, &sampler_info, nullptr, &sampler) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateSampler failed";
        cleanup();
        return result;
    }

    VkDescriptorSetLayoutBinding ubo_bindings[9] = {};
    for (uint32_t i = 0; i < 9; ++i) {
        ubo_bindings[i].binding = i;
        ubo_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        ubo_bindings[i].descriptorCount = 1;
        ubo_bindings[i].stageFlags =
            i < 6 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo ubo_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ubo_layout_info.bindingCount = 9;
    ubo_layout_info.pBindings = ubo_bindings;
    if (fn.vkCreateDescriptorSetLayout(handle, &ubo_layout_info, nullptr, &ubo_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorSetLayout (UBO) failed";
        cleanup();
        return result;
    }
    VkDescriptorSetLayoutBinding texture_binding{};
    texture_binding.binding = 0;
    texture_binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    texture_binding.descriptorCount = 1;
    texture_binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo texture_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    texture_layout_info.bindingCount = 1;
    texture_layout_info.pBindings = &texture_binding;
    if (fn.vkCreateDescriptorSetLayout(handle, &texture_layout_info, nullptr,
                                       &texture_layout) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorSetLayout (texture) failed";
        cleanup();
        return result;
    }
    const VkDescriptorSetLayout set_layouts[2] = {ubo_layout, texture_layout};
    VkPipelineLayoutCreateInfo pipeline_layout_info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 2;
    pipeline_layout_info.pSetLayouts = set_layouts;
    if (fn.vkCreatePipelineLayout(handle, &pipeline_layout_info, nullptr, &pipeline_layout) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreatePipelineLayout failed";
        cleanup();
        return result;
    }
    VkDescriptorPoolSize pool_sizes[2] = {};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    pool_sizes[0].descriptorCount = 9;
    pool_sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_sizes[1].descriptorCount = 1;
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 2;
    pool_info.poolSizeCount = 2;
    pool_info.pPoolSizes = pool_sizes;
    if (fn.vkCreateDescriptorPool(handle, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateDescriptorPool failed";
        cleanup();
        return result;
    }
    VkDescriptorSetAllocateInfo allocate_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate_info.descriptorPool = descriptor_pool;
    allocate_info.descriptorSetCount = 2;
    allocate_info.pSetLayouts = set_layouts;
    VkDescriptorSet sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    if (fn.vkAllocateDescriptorSets(handle, &allocate_info, sets) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkAllocateDescriptorSets failed";
        cleanup();
        return result;
    }
    ubo_set = sets[0];
    texture_set = sets[1];
    VkDescriptorBufferInfo buffer_infos[9] = {};
    VkWriteDescriptorSet writes[10] = {};
    for (uint32_t i = 0; i < 9; ++i) {
        const size_t cb_index = i < 6 ? i : i - 6;
        const std::vector<uint8_t>& cb = i < 6 ? draw.vs_cbs[cb_index] : draw.ps_cbs[cb_index];
        buffer_infos[i] = {uniform_buffers[i].buffer, 0, cb.size()};
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = ubo_set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[i].pBufferInfo = &buffer_infos[i];
    }
    VkDescriptorImageInfo image_info{};
    image_info.sampler = sampler;
    image_info.imageView = texture_image.view;
    image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    writes[9].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[9].dstSet = texture_set;
    writes[9].dstBinding = 0;
    writes[9].descriptorCount = 1;
    writes[9].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[9].pImageInfo = &image_info;
    fn.vkUpdateDescriptorSets(handle, 10, writes, 0, nullptr);

    VkAttachmentDescription attachments[2] = {};
    attachments[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    attachments[1].format = VK_FORMAT_D16_UNORM;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference color_reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_reference{
        1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_reference;
    subpass.pDepthStencilAttachment = &depth_reference;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = 2;
    render_pass_info.pAttachments = attachments;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    if (fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateRenderPass failed";
        cleanup();
        return result;
    }
    const VkImageView framebuffer_views[2] = {color_image.view, depth_image.view};
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 2;
    framebuffer_info.pAttachments = framebuffer_views;
    framebuffer_info.width = draw.width;
    framebuffer_info.height = draw.height;
    framebuffer_info.layers = 1;
    if (fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateFramebuffer failed";
        cleanup();
        return result;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    VkVertexInputBindingDescription vertex_binding_descriptions[2] = {};
    for (size_t i = 0; i < draw.vertex_bindings.size(); ++i) {
        vertex_binding_descriptions[i] = {draw.vertex_bindings[i].slot,
                                          draw.vertex_bindings[i].stride,
                                          VK_VERTEX_INPUT_RATE_VERTEX};
    }
    std::array<VkVertexInputAttributeDescription, 4> attributes{};
    for (size_t i = 0; i < draw.attributes.size(); ++i) {
        VkFormat attribute_format = VK_FORMAT_UNDEFINED;
        if (!ToVkVertexFormat(draw.attributes[i].format, draw.attributes[i].location,
                              &attribute_format)) {
            result.outcome = "unsupported-capture";
            result.error = "captured vertex format is not supported";
            cleanup();
            return result;
        }
        attributes[i] = {draw.attributes[i].location, draw.attributes[i].slot,
                         attribute_format, draw.attributes[i].offset};
    }
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex_input.vertexBindingDescriptionCount = 2;
    vertex_input.pVertexBindingDescriptions = vertex_binding_descriptions;
    vertex_input.vertexAttributeDescriptionCount =
        static_cast<uint32_t>(draw.attributes.size());
    vertex_input.pVertexAttributeDescriptions = attributes.data();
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
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth_stencil{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_TRUE;
    depth_stencil.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    depth_stencil.depthBoundsTestEnable = VK_FALSE;
    depth_stencil.stencilTestEnable = VK_FALSE;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_FALSE;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = 1;
    color_blend.pAttachments = &blend;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                             VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    if (fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info, nullptr,
                                     &pipeline) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateGraphicsPipelines failed";
        cleanup();
        return result;
    }
    result.pipeline_created = true;

    VkCommandBuffer command = device->AllocateCommandBuffer(&error);
    VkFence fence = command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
    if (!command || !fence) {
        if (command) device->FreeCommandBuffer(command);
        if (fence) fn.vkDestroyFence(handle, fence, nullptr);
        result.outcome = "setup-failed";
        result.error = error.empty() ? "command buffer/fence creation failed" : error;
        cleanup();
        return result;
    }

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.image = color_image.image;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {draw.width, draw.height, 1};
    fn.vkCmdCopyBufferToImage(command, color_upload.buffer, color_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr,
                            0, nullptr, 1, &barrier);

    barrier.image = texture_image.image;
    barrier.subresourceRange.levelCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy texture_copy{};
    texture_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    texture_copy.imageSubresource.layerCount = 1;
    texture_copy.imageExtent = {draw.texture.width, draw.texture.height, 1};
    fn.vkCmdCopyBufferToImage(command, texture_upload.buffer, texture_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &texture_copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);

    barrier.image = depth_image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy depth_copy{};
    depth_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    depth_copy.imageSubresource.layerCount = 1;
    depth_copy.imageExtent = {draw.depth_width, draw.depth_height, 1};
    fn.vkCmdCopyBufferToImage(command, depth_upload.buffer, depth_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &depth_copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);

    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {draw.width, draw.height};
    fn.vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0,
                               1, &ubo_set, 0, nullptr);
    fn.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1,
                               1, &texture_set, 0, nullptr);
    VkBuffer vertex_handles[2] = {vertex_buffers[0].buffer, vertex_buffers[1].buffer};
    VkDeviceSize vertex_offsets[2] = {0, 0};
    fn.vkCmdBindVertexBuffers(command, 0, 2, vertex_handles, vertex_offsets);
    fn.vkCmdBindIndexBuffer(command, index_buffer.buffer, 0, VK_INDEX_TYPE_UINT16);
    VkViewport viewport{draw.viewport_x, draw.viewport_y + draw.viewport_height,
                        draw.viewport_width, -draw.viewport_height, 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {draw.width, draw.height}};
    fn.vkCmdSetViewport(command, 0, 1, &viewport);
    fn.vkCmdSetScissor(command, 0, 1, &scissor);
    fn.vkCmdDrawIndexed(command, draw.index_count, 1, draw.start_index, draw.base_vertex, 0);
    fn.vkCmdEndRenderPass(command);
    VkMemoryBarrier to_transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    to_transfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_transfer, 0, nullptr,
                            0, nullptr);
    fn.vkCmdCopyImageToBuffer(command, color_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1,
                              &copy);
    fn.vkEndCommandBuffer(command);

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    if (submit_result != VK_SUCCESS ||
        fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        result.outcome = "failed";
        result.error = "ATLYSS preview submit/wait failed";
        cleanup();
        return result;
    }
    result.render_ok = true;
    result.reference_available = true;
    result.rtv_changed = draw.before != draw.after;
    result.comparison_ran = true;
    result.reference_checksum = HashBytes(draw.after);
    const std::vector<uint8_t> rendered(
        static_cast<const uint8_t*>(readback.mapped),
        static_cast<const uint8_t*>(readback.mapped) + draw.after.size());
    result.rendered_checksum = HashBytes(rendered);
    result.rendered_pixels = rendered;
    const CapturedDrawPixelComparison comparison =
        CompareCapturedDrawPixels(draw.after, rendered);
    result.max_delta = comparison.max_delta;
    result.mismatched_pixels = comparison.mismatched_pixels;
    result.pixels_match = comparison.exact;
    result.control_detected = control && !comparison.exact;
    result.negative_control_detected = control && !comparison.exact;
    if (control) {
        result.success = result.pipeline_created && result.render_ok &&
                         result.comparison_ran && result.control_detected;
        result.outcome = result.success ? "control-detected" : "control-failed";
        if (!result.success) {
            result.error = "ATLYSS preview negative control did not change the output";
        }
    } else {
        result.success = result.pipeline_created && result.render_ok &&
                         result.pixels_match;
        result.outcome = result.success ? "game-atlyss-preview-replayed" : "failed";
        if (!result.success) {
            result.error = "ATLYSS preview replay did not match the captured RTV";
        }
    }
    result.note =
        "ATLYSS character-preview replay. The captured vs_4_0/ps_4_0 were "
        "hand-translated in atlyss_preview.vert/frag. The VS consumes six constant "
        "buffers (CB0 UV, CB1 fog scale, CB2 spherical-harmonic ambient, CB3 world, "
        "CB4 view-projection, CB5 fog density); the PS consumes CB0-CB2 and the "
        "captured 4x4 RGBA8 texture. The replay uploads all six VS CBs, three PS CBs, "
        "both vertex streams (slot 1 is a stride-0 constant color expanded per vertex), "
        "the R16 index buffer and the captured D16 depth target, then runs the draw "
        "with GREATER_EQUAL depth writes, back-face culling and no blending. One draw "
        "only.";
    if (control) {
        result.note +=
            " Negative control: a magenta pixel shader replaces the captured PS; a "
            "nonzero delta is expected.";
    }
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    cleanup();
    result.validation_error_count = instance->validation_error_count();
    return result;
}

struct CapturedStencilPassResult {
    bool pipeline_created = false;
    bool render_ok = false;
    std::string error;
    std::vector<uint8_t> stencil;
};

CapturedStencilPassResult RenderCapturedStencilPass(
    vk::Device* device, const CapturedStencilClearDraw& draw,
    const std::vector<uint8_t>& depth_data,
    const std::vector<uint8_t>& stencil_data, bool force_fail) {
    CapturedStencilPassResult result;
    if (device == nullptr) {
        result.error = "stencil pass device is null";
        return result;
    }
    const size_t pixel_count = static_cast<size_t>(draw.width) * draw.height;
    if (depth_data.size() != pixel_count * 4 ||
        stencil_data.size() != pixel_count) {
        result.error = "stencil pass input size mismatch";
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();
    std::string error;

    const std::vector<uint8_t> vs_spirv(vultra::shaders::stencil_fullscreen_vert.begin(),
                                        vultra::shaders::stencil_fullscreen_vert.end());
    const std::vector<uint8_t> ps_spirv(vultra::shaders::stencil_empty_frag.begin(),
                                        vultra::shaders::stencil_empty_frag.end());

    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule ps = VK_NULL_HANDLE;
    vk::ImageAllocation depth_image;
    vk::BufferAllocation depth_upload;
    vk::BufferAllocation stencil_upload;
    vk::BufferAllocation readback;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    const auto cleanup = [&]() {
        if (pipeline != VK_NULL_HANDLE) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (framebuffer != VK_NULL_HANDLE) {
            fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        }
        if (render_pass != VK_NULL_HANDLE) {
            fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        }
        if (pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        }
        device->DestroyImage(depth_image);
        device->DestroyBuffer(depth_upload);
        device->DestroyBuffer(stencil_upload);
        device->DestroyBuffer(readback);
        if (vs != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, ps, nullptr);
    };
    const auto fail = [&](std::string message) {
        result.error = std::move(message);
        cleanup();
        return result;
    };

    vs = device->CreateShaderModule(vs_spirv.data(), vs_spirv.size(), &error);
    ps = device->CreateShaderModule(ps_spirv.data(), ps_spirv.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        return fail(error.empty() ? "stencil shader module creation failed" : error);
    }
    depth_image = device->CreateImage2D(
        draw.width, draw.height, VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, &error);
    depth_upload = device->CreateBuffer(
        depth_data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    stencil_upload = device->CreateBuffer(
        stencil_data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    readback = device->CreateBuffer(
        stencil_data.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &error, true);
    if (!depth_image.image || !depth_upload.buffer || !stencil_upload.buffer ||
        !readback.buffer) {
        return fail(error.empty() ? "stencil resource creation failed" : error);
    }
    std::memcpy(depth_upload.mapped, depth_data.data(), depth_data.size());
    std::memcpy(stencil_upload.mapped, stencil_data.data(), stencil_data.size());

    VkPipelineLayoutCreateInfo pipeline_layout_info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (fn.vkCreatePipelineLayout(handle, &pipeline_layout_info, nullptr, &pipeline_layout) !=
        VK_SUCCESS) {
        return fail("vkCreatePipelineLayout failed");
    }
    VkAttachmentDescription attachment{};
    attachment.format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference depth_reference{
        0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 0;
    subpass.pDepthStencilAttachment = &depth_reference;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = 1;
    render_pass_info.pAttachments = &attachment;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    if (fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass) != VK_SUCCESS) {
        return fail("vkCreateRenderPass failed");
    }
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &depth_image.view;
    framebuffer_info.width = draw.width;
    framebuffer_info.height = draw.height;
    framebuffer_info.layers = 1;
    if (fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer) !=
        VK_SUCCESS) {
        return fail("vkCreateFramebuffer failed");
    }

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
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
    VkPipelineDepthStencilStateCreateInfo depth_stencil{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_stencil.depthTestEnable = VK_TRUE;
    depth_stencil.depthWriteEnable = VK_FALSE;
    depth_stencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    depth_stencil.depthBoundsTestEnable = VK_FALSE;
    depth_stencil.stencilTestEnable = VK_TRUE;
    depth_stencil.front.failOp = ToVkStencilOp(draw.front_fail);
    depth_stencil.front.passOp = ToVkStencilOp(draw.front_pass);
    depth_stencil.front.depthFailOp = ToVkStencilOp(draw.front_zfail);
    depth_stencil.front.compareOp =
        force_fail ? VK_COMPARE_OP_NEVER : ToVkCompareOp(draw.front_func);
    depth_stencil.front.compareMask = draw.stencil_read_mask;
    depth_stencil.front.writeMask = draw.stencil_write_mask;
    depth_stencil.front.reference = draw.stencil_ref;
    depth_stencil.back.failOp = ToVkStencilOp(draw.back_fail);
    depth_stencil.back.passOp = ToVkStencilOp(draw.back_pass);
    depth_stencil.back.depthFailOp = ToVkStencilOp(draw.back_zfail);
    depth_stencil.back.compareOp =
        force_fail ? VK_COMPARE_OP_NEVER : ToVkCompareOp(draw.back_func);
    depth_stencil.back.compareMask = draw.stencil_read_mask;
    depth_stencil.back.writeMask = draw.stencil_write_mask;
    depth_stencil.back.reference = draw.stencil_ref;
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = 0;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                             VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    if (fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info, nullptr,
                                     &pipeline) != VK_SUCCESS) {
        return fail("vkCreateGraphicsPipelines failed");
    }
    result.pipeline_created = true;

    VkCommandBuffer command = device->AllocateCommandBuffer(&error);
    VkFence fence = command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
    if (!command || !fence) {
        if (command) device->FreeCommandBuffer(command);
        if (fence) fn.vkDestroyFence(handle, fence, nullptr);
        return fail(error.empty() ? "command buffer/fence creation failed" : error);
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = depth_image.image;
    barrier.subresourceRange.aspectMask =
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    VkBufferImageCopy depth_copy{};
    depth_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    depth_copy.imageSubresource.layerCount = 1;
    depth_copy.imageExtent = {draw.width, draw.height, 1};
    fn.vkCmdCopyBufferToImage(command, depth_upload.buffer, depth_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &depth_copy);
    VkBufferImageCopy stencil_copy{};
    stencil_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    stencil_copy.imageSubresource.layerCount = 1;
    stencil_copy.imageExtent = {draw.width, draw.height, 1};
    fn.vkCmdCopyBufferToImage(command, stencil_upload.buffer, depth_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &stencil_copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {draw.width, draw.height};
    fn.vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    VkViewport viewport{draw.viewport_x, draw.viewport_y + draw.viewport_height,
                        draw.viewport_width, -draw.viewport_height, 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {draw.width, draw.height}};
    fn.vkCmdSetViewport(command, 0, 1, &viewport);
    fn.vkCmdSetScissor(command, 0, 1, &scissor);
    fn.vkCmdDraw(command, 3, 1, 0, 0);
    fn.vkCmdEndRenderPass(command);
    barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command,
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &barrier);
    stencil_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    stencil_copy.imageExtent = {draw.width, draw.height, 1};
    fn.vkCmdCopyImageToBuffer(command, depth_image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1,
                              &stencil_copy);
    fn.vkEndCommandBuffer(command);

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    if (submit_result != VK_SUCCESS ||
        fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        return fail("stencil submit/wait failed");
    }
    const auto* mapped = static_cast<const uint8_t*>(readback.mapped);
    result.stencil.assign(mapped, mapped + stencil_data.size());
    result.render_ok = true;
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    cleanup();
    return result;
}

bool BuildSeededStencilBands(uint32_t width, uint32_t height,
                             uint32_t read_mask, uint32_t write_mask,
                             uint32_t reference, float viewport_x,
                             float viewport_y, float viewport_width,
                             float viewport_height, std::vector<uint8_t>* seed,
                             std::vector<uint8_t>* expected) {
    if (seed == nullptr || expected == nullptr || width == 0 || height == 0 ||
        width > 8192 || height > 8192 || !std::isfinite(viewport_x) ||
        !std::isfinite(viewport_y) || !std::isfinite(viewport_width) ||
        !std::isfinite(viewport_height) || viewport_width <= 0.0f ||
        viewport_height <= 0.0f || viewport_width > 8192.0f ||
        viewport_height > 8192.0f || std::fabs(viewport_x) > 8192.0f ||
        std::fabs(viewport_y) > 8192.0f) {
        return false;
    }
    read_mask &= 0xFFu;
    write_mask &= 0xFFu;
    reference &= 0xFFu;
    const int viewport_x0 =
        (std::max)(0, static_cast<int>(std::floor(viewport_x)));
    const int viewport_y0 =
        (std::max)(0, static_cast<int>(std::floor(viewport_y)));
    const int viewport_x1 = (std::min)(
        static_cast<int>(width),
        static_cast<int>(std::ceil(viewport_x + viewport_width)));
    const int viewport_y1 = (std::min)(
        static_cast<int>(height),
        static_cast<int>(std::ceil(viewport_y + viewport_height)));
    const size_t pixel_count = static_cast<size_t>(width) * height;
    seed->assign(pixel_count, 0);
    expected->assign(pixel_count, 0);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t index = static_cast<size_t>(y) * width + x;
            uint8_t value = 1;
            if (x * 3 < width) {
                value = 16;
            } else if (x * 3 < width * 2) {
                value = 17;
            }
            (*seed)[index] = value;
            uint8_t expected_value = value;
            const bool covered =
                static_cast<int>(x) >= viewport_x0 &&
                static_cast<int>(x) < viewport_x1 &&
                static_cast<int>(y) >= viewport_y0 &&
                static_cast<int>(y) < viewport_y1;
            if (covered &&
                (static_cast<uint32_t>(value) & read_mask) ==
                    (reference & read_mask)) {
                expected_value = static_cast<uint8_t>(
                    static_cast<uint32_t>(value) & ~write_mask);
            }
            (*expected)[index] = expected_value;
        }
    }
    return true;
}

void FillStencilReplayState(const CapturedStencilClearDraw& draw,
                            CapturedDrawReplayResult* result) {
    if (result == nullptr) return;
    result->draw_index = draw.draw_index;
    result->draw_type = "Draw";
    result->width = draw.width;
    result->height = draw.height;
    result->format = "D32_FLOAT_S8X24_STENCIL";
    result->vs_dxbc_hash = draw.vs_hash;
    result->ps_dxbc_hash = draw.ps_hash;
    result->stencil_capture_changed = draw.stencil_before != draw.stencil_after;
    result->stencil_read_mask = draw.stencil_read_mask;
    result->stencil_write_mask = draw.stencil_write_mask;
    result->stencil_reference = draw.stencil_ref;
    result->stencil_read_only = draw.stencil_read_only;
    result->stencil_sample_mask = draw.sample_mask;
    result->stencil_front_func = draw.front_func;
    result->stencil_front_pass = draw.front_pass;
    result->stencil_front_fail = draw.front_fail;
    result->stencil_front_zfail = draw.front_zfail;
    result->stencil_back_func = draw.back_func;
    result->stencil_back_pass = draw.back_pass;
    result->stencil_back_fail = draw.back_fail;
    result->stencil_back_zfail = draw.back_zfail;
    result->stencil_topology = draw.topology;
    result->stencil_scissor = draw.scissor_enable;
    result->viewport_x = draw.viewport_x;
    result->viewport_y = draw.viewport_y;
    result->viewport_width = draw.viewport_width;
    result->viewport_height = draw.viewport_height;
}

CapturedDrawReplayResult RunCapturedStencilClearReplay(const std::string& capture_dir,
                                                       bool validation, bool force_fail,
                                                       int gpu_index, bool seeded) {
    CapturedDrawReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "game-stencil-clear-replay";
    result.validation_requested = validation;
    result.control = force_fail && !seeded;
    result.stencil_seeded = seeded;

    CapturedStencilClearDraw draw;
    std::string error;
    if (!LoadCapturedStencilClearDraw(capture_dir, &draw, &error, seeded)) {
        result.outcome = "unsupported-capture";
        result.error = error;
        FillStencilReplayState(draw, &result);
        return result;
    }
    FillStencilReplayState(draw, &result);

    const std::vector<uint8_t> vs_spirv(vultra::shaders::stencil_fullscreen_vert.begin(),
                                        vultra::shaders::stencil_fullscreen_vert.end());
    const std::vector<uint8_t> ps_spirv(vultra::shaders::stencil_empty_frag.begin(),
                                        vultra::shaders::stencil_empty_frag.end());
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));

    vk::Loader loader;
    if (!loader.Initialize(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, &error);
    if (!instance) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_error_count = instance->validation_error_count();
    result.validation_note = std::string(instance->validation_note());
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = SelectReplayGpu(gpus, gpu_index, &error);
    if (selected == nullptr) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.vulkan_gpu = selected->name;
    auto device = vk::Device::Create(loader, *selected, validation, &error);
    if (!device) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }

    const std::vector<uint8_t> depth_data =
        PackDepthAspect(draw.depth_format, draw.width, draw.height, draw.depth_before);
    if (depth_data.empty()) {
        result.outcome = "setup-failed";
        result.error = "stencil capture depth aspect could not be packed";
        return result;
    }

    const auto compare = [](const std::vector<uint8_t>& reference,
                            const std::vector<uint8_t>& rendered) {
        CapturedDrawPixelComparison comparison;
        if (reference.empty() || reference.size() != rendered.size()) {
            return comparison;
        }
        for (size_t i = 0; i < reference.size(); ++i) {
            const uint32_t expected = reference[i];
            const uint32_t actual = rendered[i];
            const uint32_t delta =
                expected > actual ? expected - actual : actual - expected;
            if (delta != 0) ++comparison.mismatched_pixels;
            if (delta > comparison.max_delta) comparison.max_delta = delta;
        }
        comparison.exact = comparison.mismatched_pixels == 0;
        return comparison;
    };

    char stencil_state[320] = {};
    std::snprintf(stencil_state, sizeof(stencil_state),
                  "captured EQUAL/ZERO stencil state with read mask 0x%02X, write "
                  "mask 0x%02X, reference %u, triangle-list topology and no scissor",
                  draw.stencil_read_mask, draw.stencil_write_mask, draw.stencil_ref);

    if (!seeded) {
        const auto pass = RenderCapturedStencilPass(
            device.get(), draw, depth_data, draw.stencil_before, force_fail);
        result.pipeline_created = pass.pipeline_created;
        result.render_ok = pass.render_ok;
        if (!pass.render_ok) {
            result.outcome = "failed";
            result.error = pass.error.empty() ? "stencil pass failed" : pass.error;
            result.validation_error_count = instance->validation_error_count();
            return result;
        }
        result.reference_available = true;
        result.comparison_ran = true;
        result.reference_checksum = HashBytes(draw.stencil_after);
        result.rendered_checksum = HashBytes(pass.stencil);
        const auto comparison = compare(draw.stencil_after, pass.stencil);
        result.max_delta = comparison.max_delta;
        result.mismatched_pixels = comparison.mismatched_pixels;
        result.pixels_match = comparison.exact;
        if (force_fail) {
            result.control_detected = !comparison.exact;
            result.negative_control_detected = result.control_detected;
            result.success = result.pipeline_created && result.render_ok &&
                             result.comparison_ran && result.control_detected;
            result.outcome = result.success ? "control-detected" : "control-failed";
            if (!result.success) {
                result.error = "forced stencil-fail control did not change stencil";
            }
        } else {
            result.success = result.pipeline_created && result.render_ok &&
                             result.pixels_match;
            result.outcome = result.success ? "game-stencil-clear-replayed" : "failed";
            if (!result.success) {
                result.error =
                    "stencil replay did not match the captured stencil buffer";
            }
        }
        result.note =
            "Lethal Company stencil-only fullscreen pass. The captured draw has no "
            "color RTV and no vertex buffer; the replay uses a fullscreen SV_VertexID "
            "triangle and an empty pixel shader, uploads the captured D32_FLOAT_S8X24 "
            "depth plane and stencil plane, then runs the " +
            std::string(stencil_state) +
            ". The stencil aspect is read back and compared byte-for-byte with the "
            "captured stencil-after plane; the forced control uses NEVER comparison "
            "and must leave the stencil unchanged. This validates stencil "
            "state/content, not color output.";
        result.validation_error_count = instance->validation_error_count();
        return result;
    }

    // The captured Lethal Company buffer is all zero in this scene, so an exact
    // replay cannot exercise the EQUAL test or the ZERO pass op. The seeded pass
    // uses the captured state and a synthetic fullscreen triangle at the captured
    // full-target viewport with three deterministic bands:
    //   16 -> (16 & 0x12) == (16 & 0x12) -> pass -> ZERO masked -> 0
    //   17 -> (17 & 0x12) == (16 & 0x12) -> pass -> ZERO masked -> 1 (read
    //         mask ignores bit 0; write mask 0x12 preserves it)
    //    1 -> ( 1 & 0x12) != (16 & 0x12) -> fail -> KEEP -> 1
    // The NEVER control must preserve all three bands.
    std::vector<uint8_t> seed;
    std::vector<uint8_t> expected;
    if (!BuildSeededStencilBands(draw.width, draw.height, draw.stencil_read_mask,
                                 draw.stencil_write_mask, draw.stencil_ref,
                                 draw.viewport_x, draw.viewport_y,
                                 draw.viewport_width, draw.viewport_height, &seed,
                                 &expected)) {
        result.outcome = "setup-failed";
        result.error = "seeded stencil bands could not be built";
        return result;
    }

    const auto exact = RenderCapturedStencilPass(
        device.get(), draw, depth_data, draw.stencil_before, false);
    if (!exact.render_ok) {
        result.outcome = "failed";
        result.error = exact.error.empty() ? "stencil exact pass failed" : exact.error;
        result.validation_error_count = instance->validation_error_count();
        return result;
    }
    result.pipeline_created = exact.pipeline_created;
    result.render_ok = exact.render_ok;
    result.reference_available = true;
    result.comparison_ran = true;
    result.reference_checksum = HashBytes(draw.stencil_after);
    result.rendered_checksum = HashBytes(exact.stencil);
    const auto exact_comparison = compare(draw.stencil_after, exact.stencil);
    result.max_delta = exact_comparison.max_delta;
    result.mismatched_pixels = exact_comparison.mismatched_pixels;
    result.pixels_match = exact_comparison.exact;

    const auto probe =
        RenderCapturedStencilPass(device.get(), draw, depth_data, seed, false);
    if (!probe.render_ok) {
        result.outcome = "failed";
        result.error = probe.error.empty() ? "seeded stencil pass failed" : probe.error;
        result.validation_error_count = instance->validation_error_count();
        return result;
    }
    result.seeded_reference_checksum = HashBytes(expected);
    result.seeded_rendered_checksum = HashBytes(probe.stencil);
    const auto probe_comparison = compare(expected, probe.stencil);
    result.seeded_match = probe_comparison.exact;
    result.seeded_max_delta = probe_comparison.max_delta;
    result.seeded_mismatched_pixels = probe_comparison.mismatched_pixels;

    const auto control =
        RenderCapturedStencilPass(device.get(), draw, depth_data, seed, true);
    if (!control.render_ok) {
        result.outcome = "failed";
        result.error = control.error.empty() ? "stencil control pass failed"
                                             : control.error;
        result.validation_error_count = instance->validation_error_count();
        return result;
    }
    const auto control_vs_seed = compare(seed, control.stencil);
    const auto control_vs_expected = compare(expected, control.stencil);
    result.seeded_control_match =
        control_vs_seed.exact && !control_vs_expected.exact;
    result.control_detected = result.seeded_control_match;
    result.negative_control_detected = result.seeded_control_match;
    result.success = result.pipeline_created && result.render_ok &&
                     probe.pipeline_created && probe.render_ok &&
                     control.pipeline_created && control.render_ok &&
                     result.pixels_match && result.seeded_match &&
                     result.seeded_control_match;
    result.outcome = result.success ? "stencil-state-seeded-replayed" : "failed";
    if (!result.success) {
        if (!result.pixels_match) {
            result.error = "captured stencil replay did not match the captured buffer";
        } else if (!result.seeded_match) {
            result.error = "seeded stencil replay did not match the expected bands";
        } else {
            result.error = "NEVER control did not preserve the seeded stencil";
        }
    }
    const bool identical_planes = draw.stencil_before == draw.stencil_after;
    const bool before_all_zero =
        std::all_of(draw.stencil_before.begin(), draw.stencil_before.end(),
                    [](uint8_t value) { return value == 0; });
    std::string capture_state;
    if (identical_planes && before_all_zero) {
        capture_state =
            "The captured stencil-before and stencil-after planes are identical "
            "(all zero), so the exact pass is non-diagnostic; ";
    } else if (identical_planes) {
        capture_state =
            "The captured stencil-before and stencil-after planes are identical "
            "(nonzero), so the exact pass cannot observe a change; ";
    } else {
        capture_state =
            "The captured stencil-before and stencil-after planes differ, so the "
            "exact pass validates the captured change; ";
    }
    result.note =
        "Lethal Company stencil-only fullscreen pass. The captured draw has no color "
        "RTV and no vertex buffer; the replay uses a fullscreen SV_VertexID triangle "
        "and an empty pixel shader at the captured full-target viewport, uploads the "
        "captured D32_FLOAT_S8X24 depth plane and stencil plane, then runs the " +
        std::string(stencil_state) + ". " + capture_state +
        "the seeded pass writes 16/17/1 bands, expects the EQUAL+ZERO path to clear "
        "the masked bits of the first two bands (17 becomes 1 because bit 0 is "
        "outside the write mask) and preserve the third, and the NEVER control must "
        "leave all bands unchanged. This validates stencil state translation, not "
        "game-authored stencil content or color output.";
    result.validation_error_count = instance->validation_error_count();
    return result;
}


struct CapturedMrtDraw {
    uint32_t draw_index = 0;
    uint32_t slot_count = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    std::string vs_hash;
    std::string ps_hash;
    std::vector<std::vector<uint8_t>> rtv_before;
    std::vector<std::vector<uint8_t>> rtv_after;
};

bool LoadCapturedMrtDraw(const std::string& directory, CapturedMrtDraw* draw,
                         std::string* error) {
    const std::filesystem::path root = platform::WideFromUtf8(directory);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        *error = "manifest.txt is missing";
        return false;
    }
    const auto values = ParseTokens(manifest);
    const auto type = values.find("type");
    if (type == values.end() || type->second != "Draw") {
        *error = "MRT replay requires a Draw capture";
        return false;
    }
    uint32_t vertex_count = 0, start_vertex = 0, stride = 0, vb_bytes = 0;
    uint32_t input_elements = 0, rtv_count = 0;
    uint32_t topology = 0, blend = 1, write_mask = 0, blend1 = 1;
    uint32_t write_mask1 = 0, depth = 1, scissor = 1, sample_mask = 0;
    uint32_t fill = 0, cull = 0, independent_blend = 1;
    if (!ParseU32(values, "draw_index", &draw->draw_index) ||
        !ParseU32(values, "vertex_count", &vertex_count) ||
        !ParseU32(values, "start_vertex", &start_vertex) ||
        !ParseU32(values, "stride", &stride) ||
        !ParseU32(values, "vb_bytes", &vb_bytes) ||
        !ParseU32(values, "input_elements", &input_elements) ||
        !ParseU32(values, "rtv_count", &rtv_count) ||
        !ParseU32(values, "topology", &topology) ||
        !ParseU32(values, "blend", &blend) ||
        !ParseU32(values, "write_mask", &write_mask) ||
        !ParseU32(values, "blend1", &blend1) ||
        !ParseU32(values, "write_mask1", &write_mask1) ||
        !ParseU32(values, "depth", &depth) ||
        !ParseU32(values, "scissor", &scissor) ||
        !ParseU32(values, "sample_mask", &sample_mask) ||
        !ParseU32(values, "fill", &fill) ||
        !ParseU32(values, "cull", &cull) ||
        !ParseU32(values, "independent_blend", &independent_blend)) {
        *error = "manifest.txt is missing MRT state";
        return false;
    }
    if (rtv_count < 2 || rtv_count > 4) {
        *error = "MRT replay requires two to four render targets";
        return false;
    }
    draw->slot_count = rtv_count;
    draw->rtv_before.assign(rtv_count, {});
    draw->rtv_after.assign(rtv_count, {});
    for (uint32_t slot = 0; slot < rtv_count; ++slot) {
        char key_format[32] = {};
        char key_width[32] = {};
        char key_height[32] = {};
        char key_samples[32] = {};
        char key_ok[32] = {};
        if (slot == 0) {
            std::snprintf(key_format, sizeof(key_format), "rtv_format");
            std::snprintf(key_width, sizeof(key_width), "rtv_width");
            std::snprintf(key_height, sizeof(key_height), "rtv_height");
            std::snprintf(key_samples, sizeof(key_samples), "rtv_samples");
            std::snprintf(key_ok, sizeof(key_ok), "rtv_ok");
        } else {
            std::snprintf(key_format, sizeof(key_format), "rtv%u_format", slot);
            std::snprintf(key_width, sizeof(key_width), "rtv%u_width", slot);
            std::snprintf(key_height, sizeof(key_height), "rtv%u_height", slot);
            std::snprintf(key_samples, sizeof(key_samples), "rtv%u_samples", slot);
            std::snprintf(key_ok, sizeof(key_ok), "rtv%u_ok", slot);
        }
        uint32_t format = 0, width = 0, height = 0, samples = 1, ok = 0;
        if (!ParseU32(values, key_format, &format) ||
            !ParseU32(values, key_width, &width) ||
            !ParseU32(values, key_height, &height) ||
            !ParseU32(values, key_samples, &samples) ||
            !ParseU32(values, key_ok, &ok)) {
            *error = "manifest.txt is missing MRT slot " +
                     std::to_string(slot) + " state";
            return false;
        }
        if (format != 28 || width != 640 || height != 360 ||
            samples != 1 || ok != 1) {
            *error = "MRT replay requires 640x360 single-sample RGBA8 targets";
            return false;
        }
    }
    for (uint32_t slot = rtv_count; slot < 4; ++slot) {
        char key_format[32] = {};
        std::snprintf(key_format, sizeof(key_format), "rtv%u_format", slot);
        if (values.find(key_format) != values.end()) {
            *error = "unexpected render-target metadata for slot " +
                     std::to_string(slot);
            return false;
        }
    }
    const auto viewport = values.find("viewport");
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &viewport_x,
                 &viewport_y, &viewport_width, &viewport_height) != 4) {
        *error = "manifest.txt has an invalid MRT viewport";
        return false;
    }
    if (vertex_count != 3 || start_vertex != 0 || stride != 0 ||
        vb_bytes != 0 || input_elements != 0 || topology != 4 || blend != 0 ||
        blend1 != 0 || write_mask != 15 || write_mask1 != 15 || depth != 0 ||
        scissor != 0 || sample_mask != 0xFFFFFFFFu || fill != 3 ||
        cull != 1 || independent_blend != 0 ||
        viewport_x != 0.0f || viewport_y != 0.0f ||
        viewport_width != 640.0f || viewport_height != 360.0f) {
        *error = "MRT replay requires the synthetic 640x360 two-to-four-target Draw";
        return false;
    }
    draw->width = 640;
    draw->height = 360;
    draw->viewport_x = viewport_x;
    draw->viewport_y = viewport_y;
    draw->viewport_width = viewport_width;
    draw->viewport_height = viewport_height;
    if (!ParseHash(values, "vs", &draw->vs_hash) ||
        !ParseHash(values, "ps", &draw->ps_hash)) {
        *error = "manifest.txt is missing MRT shader hashes";
        return false;
    }
    constexpr const char* kMrtVsHash = "0xc24cda9fb6e606e2";
    constexpr const char* kMrtPsHash = "0xa8a7d9a6f76dc561";
    constexpr const char* kMrtMultiPsHash = "0x12eccd4ccf645a7b";
    if (draw->vs_hash != kMrtVsHash) {
        *error = "MRT replay requires the synthetic probe vertex shader";
        return false;
    }
    if (rtv_count == 2) {
        if (draw->ps_hash != kMrtPsHash) {
            *error = "MRT replay requires the synthetic two-target probe PS";
            return false;
        }
    } else if (kMrtMultiPsHash[0] != '\0' &&
               draw->ps_hash != kMrtMultiPsHash) {
        *error = "MRT replay requires the synthetic multi-target probe PS";
        return false;
    }
    const size_t expected = static_cast<size_t>(640) * 360 * 4;
    for (uint32_t slot = 0; slot < rtv_count; ++slot) {
        const std::string probe_name =
            slot == 0 ? "rtv_probe.txt"
                      : "rtv" + std::to_string(slot) + "_probe.txt";
        std::string probe;
        if (!ReadText(root / probe_name, &probe) ||
            probe.find("rtv_format=28") == std::string::npos) {
            *error = "MRT replay requires an RGBA8 RTV probe for every slot";
            return false;
        }
        const std::string before_name =
            slot == 0 ? "rtv_before.bin"
                      : "rtv" + std::to_string(slot) + "_before.bin";
        const std::string after_name =
            slot == 0 ? "rtv_after.bin"
                      : "rtv" + std::to_string(slot) + "_after.bin";
        if (!ReadFile(root / before_name, &draw->rtv_before[slot]) ||
            !ReadFile(root / after_name, &draw->rtv_after[slot])) {
            *error = "MRT replay requires before/after files for every slot";
            return false;
        }
        if (draw->rtv_before[slot].size() != expected ||
            draw->rtv_after[slot].size() != expected) {
            *error = "MRT RTV files do not match the 640x360 RGBA8 target";
            return false;
        }
        if (draw->rtv_before[slot] == draw->rtv_after[slot]) {
            *error = "MRT capture did not change every target";
            return false;
        }
    }
    for (uint32_t a = 0; a < rtv_count; ++a) {
        for (uint32_t b = a + 1; b < rtv_count; ++b) {
            if (draw->rtv_after[a] == draw->rtv_after[b]) {
                *error = "MRT capture targets are identical";
                return false;
            }
        }
    }
    return true;
}

CapturedDrawReplayResult RunCapturedMrtReplay(const std::string& capture_dir,
                                              bool validation, bool control,
                                              int gpu_index) {
    CapturedDrawReplayResult result;
    result.capture_dir = capture_dir;
    result.outcome = "mrt-replay";
    result.validation_requested = validation;
    result.control = control;

    CapturedMrtDraw draw;
    std::string error;
    if (!LoadCapturedMrtDraw(capture_dir, &draw, &error)) {
        result.outcome = "unsupported-capture";
        result.error = error;
        return result;
    }
    result.draw_index = draw.draw_index;
    result.draw_type = "Draw";
    result.width = draw.width;
    result.height = draw.height;
    result.rtv_samples = 1;
    result.format =
        "R8G8B8A8_UNORM_MRT" + std::to_string(draw.slot_count);
    result.vs_dxbc_hash = draw.vs_hash;
    result.ps_dxbc_hash = draw.ps_hash;
    result.viewport_x = draw.viewport_x;
    result.viewport_y = draw.viewport_y;
    result.viewport_width = draw.viewport_width;
    result.viewport_height = draw.viewport_height;
    result.mrt_slot_count = draw.slot_count;
    result.mrt_slot_changed.resize(draw.slot_count, false);
    result.mrt_slot_match.resize(draw.slot_count, false);
    result.mrt_slot_mismatched.resize(draw.slot_count, 0);
    result.mrt_slot_max_delta.resize(draw.slot_count, 0);
    result.mrt_slot_reference.resize(draw.slot_count, 0);
    result.mrt_slot_rendered.resize(draw.slot_count, 0);
    for (uint32_t slot = 0; slot < draw.slot_count; ++slot) {
        result.mrt_slot_changed[slot] =
            draw.rtv_before[slot] != draw.rtv_after[slot];
    }
    result.mrt_rtv0_changed = result.mrt_slot_changed[0];
    result.mrt_rtv1_changed = result.mrt_slot_changed[1];

    const std::vector<uint8_t> vs_spirv(vultra::shaders::mrt_probe_vert.begin(),
                                        vultra::shaders::mrt_probe_vert.end());
    const std::vector<uint8_t> ps_spirv =
        control
            ? std::vector<uint8_t>(
                  vultra::shaders::mrt_probe_control_frag.begin(),
                  vultra::shaders::mrt_probe_control_frag.end())
            : (draw.slot_count == 2
                   ? std::vector<uint8_t>(
                         vultra::shaders::mrt_probe_frag.begin(),
                         vultra::shaders::mrt_probe_frag.end())
                   : std::vector<uint8_t>(
                         vultra::shaders::mrt_probe_multi_frag.begin(),
                         vultra::shaders::mrt_probe_multi_frag.end()));
    result.vs_spirv_hash = HexHash(HashBytes(vs_spirv));
    result.ps_spirv_hash = HexHash(HashBytes(ps_spirv));

    vk::Loader loader;
    if (!loader.Initialize(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, &error);
    if (!instance) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.validation_enabled = instance->validation_enabled();
    result.validation_error_count = instance->validation_error_count();
    result.validation_note = std::string(instance->validation_note());
    const auto gpus = instance->EnumerateGpus(&error);
    const gpu::GpuInfo* selected = SelectReplayGpu(gpus, gpu_index, &error);
    if (selected == nullptr) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.vulkan_gpu = selected->name;
    auto device = vk::Device::Create(loader, *selected, validation, &error);
    if (!device) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();

    VkShaderModule vs = VK_NULL_HANDLE;
    VkShaderModule ps = VK_NULL_HANDLE;
    std::vector<vk::ImageAllocation> images(draw.slot_count);
    std::vector<vk::BufferAllocation> uploads(draw.slot_count);
    std::vector<vk::BufferAllocation> readbacks(draw.slot_count);
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const auto cleanup = [&]() {
        if (pipeline != VK_NULL_HANDLE) fn.vkDestroyPipeline(handle, pipeline, nullptr);
        if (framebuffer != VK_NULL_HANDLE) {
            fn.vkDestroyFramebuffer(handle, framebuffer, nullptr);
        }
        if (render_pass != VK_NULL_HANDLE) {
            fn.vkDestroyRenderPass(handle, render_pass, nullptr);
        }
        if (pipeline_layout != VK_NULL_HANDLE) {
            fn.vkDestroyPipelineLayout(handle, pipeline_layout, nullptr);
        }
        for (auto& image : images) device->DestroyImage(image);
        for (auto& upload : uploads) device->DestroyBuffer(upload);
        for (auto& readback : readbacks) device->DestroyBuffer(readback);
        if (vs != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, vs, nullptr);
        if (ps != VK_NULL_HANDLE) fn.vkDestroyShaderModule(handle, ps, nullptr);
    };

    vs = device->CreateShaderModule(vs_spirv.data(), vs_spirv.size(), &error);
    ps = device->CreateShaderModule(ps_spirv.data(), ps_spirv.size(), &error);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "MRT shader module creation failed" : error;
        cleanup();
        return result;
    }
    const VkImageUsageFlags image_usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const size_t target_bytes =
        static_cast<size_t>(draw.width) * draw.height * 4;
    bool resources_ok = true;
    for (uint32_t slot = 0; slot < draw.slot_count; ++slot) {
        images[slot] = device->CreateImage2D(
            draw.width, draw.height, VK_FORMAT_R8G8B8A8_UNORM, image_usage,
            VK_IMAGE_ASPECT_COLOR_BIT, &error);
        uploads[slot] = device->CreateBuffer(
            target_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        readbacks[slot] = device->CreateBuffer(
            target_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &error, true);
        resources_ok = resources_ok && images[slot].image &&
                       uploads[slot].buffer && readbacks[slot].buffer;
    }
    if (!resources_ok) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "MRT resource creation failed" : error;
        cleanup();
        return result;
    }
    for (uint32_t slot = 0; slot < draw.slot_count; ++slot) {
        std::memcpy(uploads[slot].mapped, draw.rtv_before[slot].data(),
                    target_bytes);
    }

    VkPipelineLayoutCreateInfo pipeline_layout_info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (fn.vkCreatePipelineLayout(handle, &pipeline_layout_info, nullptr,
                                  &pipeline_layout) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreatePipelineLayout failed";
        cleanup();
        return result;
    }
    VkAttachmentDescription attachments[4] = {};
    for (uint32_t i = 0; i < draw.slot_count; ++i) {
        attachments[i].format = VK_FORMAT_R8G8B8A8_UNORM;
        attachments[i].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[i].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments[i].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    VkAttachmentReference color_references[4] = {};
    for (uint32_t i = 0; i < draw.slot_count; ++i) {
        color_references[i] = {i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    }
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = draw.slot_count;
    subpass.pColorAttachments = color_references;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_TRANSFER_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    render_pass_info.attachmentCount = draw.slot_count;
    render_pass_info.pAttachments = attachments;
    render_pass_info.subpassCount = 1;
    render_pass_info.pSubpasses = &subpass;
    render_pass_info.dependencyCount = 1;
    render_pass_info.pDependencies = &dependency;
    if (fn.vkCreateRenderPass(handle, &render_pass_info, nullptr, &render_pass) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateRenderPass failed";
        cleanup();
        return result;
    }
    VkImageView views[4] = {};
    for (uint32_t i = 0; i < draw.slot_count; ++i) {
        views[i] = images[i].view;
    }
    VkFramebufferCreateInfo framebuffer_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = draw.slot_count;
    framebuffer_info.pAttachments = views;
    framebuffer_info.width = draw.width;
    framebuffer_info.height = draw.height;
    framebuffer_info.layers = 1;
    if (fn.vkCreateFramebuffer(handle, &framebuffer_info, nullptr, &framebuffer) !=
        VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateFramebuffer failed";
        cleanup();
        return result;
    }
    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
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
    VkPipelineDepthStencilStateCreateInfo depth_stencil{
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_stencil.depthTestEnable = VK_FALSE;
    depth_stencil.depthWriteEnable = VK_FALSE;
    depth_stencil.stencilTestEnable = VK_FALSE;
    VkPipelineColorBlendAttachmentState blend[4] = {};
    for (uint32_t i = 0; i < draw.slot_count; ++i) {
        blend[i].blendEnable = VK_FALSE;
        blend[i].colorWriteMask = 0xF;
    }
    VkPipelineColorBlendStateCreateInfo color_blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    color_blend.attachmentCount = draw.slot_count;
    color_blend.pAttachments = blend;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                             VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{
        VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_stencil;
    pipeline_info.pColorBlendState = &color_blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    if (fn.vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &pipeline_info,
                                     nullptr, &pipeline) != VK_SUCCESS) {
        result.outcome = "setup-failed";
        result.error = "vkCreateGraphicsPipelines failed";
        cleanup();
        return result;
    }
    result.pipeline_created = true;

    VkCommandBuffer command = device->AllocateCommandBuffer(&error);
    VkFence fence = command ? device->CreateFence(false, &error) : VK_NULL_HANDLE;
    if (!command || !fence) {
        if (command) device->FreeCommandBuffer(command);
        if (fence) fn.vkDestroyFence(handle, fence, nullptr);
        result.outcome = "setup-failed";
        result.error = error.empty() ? "command buffer/fence creation failed" : error;
        cleanup();
        return result;
    }
    const auto transition = [&](VkImage image, VkImageLayout old_layout,
                                VkImageLayout new_layout, VkAccessFlags src_access,
                                VkAccessFlags dst_access,
                                VkPipelineStageFlags src_stage,
                                VkPipelineStageFlags dst_stage) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.layerCount = 1;
        barrier.oldLayout = old_layout;
        barrier.newLayout = new_layout;
        barrier.srcAccessMask = src_access;
        barrier.dstAccessMask = dst_access;
        fn.vkCmdPipelineBarrier(command, src_stage, dst_stage, 0, 0, nullptr, 0,
                                nullptr, 1, &barrier);
    };
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    for (uint32_t slot = 0; slot < draw.slot_count; ++slot) {
        transition(images[slot].image, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                   VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT);
    }
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {draw.width, draw.height, 1};
    for (uint32_t slot = 0; slot < draw.slot_count; ++slot) {
        fn.vkCmdCopyBufferToImage(command, uploads[slot].buffer,
                                  images[slot].image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &copy);
        transition(images[slot].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT,
                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    }
    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {draw.width, draw.height};
    fn.vkCmdBeginRenderPass(command, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    VkViewport viewport{0.0f, static_cast<float>(draw.height),
                        static_cast<float>(draw.width),
                        -static_cast<float>(draw.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {draw.width, draw.height}};
    fn.vkCmdSetViewport(command, 0, 1, &viewport);
    fn.vkCmdSetScissor(command, 0, 1, &scissor);
    fn.vkCmdDraw(command, 3, 1, 0, 0);
    fn.vkCmdEndRenderPass(command);
    for (uint32_t slot = 0; slot < draw.slot_count; ++slot) {
        transition(images[slot].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_ACCESS_TRANSFER_READ_BIT,
                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT);
        fn.vkCmdCopyImageToBuffer(command, images[slot].image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  readbacks[slot].buffer, 1, &copy);
    }
    fn.vkEndCommandBuffer(command);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    if (submit_result != VK_SUCCESS ||
        fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        fn.vkDestroyFence(handle, fence, nullptr);
        device->FreeCommandBuffer(command);
        result.outcome = "failed";
        result.error = "MRT submit/wait failed";
        cleanup();
        return result;
    }
    std::vector<std::vector<uint8_t>> rendered(draw.slot_count);
    bool all_match = true;
    bool all_changed = true;
    bool all_mismatch = true;
    uint32_t total_mismatched = 0;
    uint32_t max_delta = 0;
    result.render_ok = true;
    result.reference_available = true;
    result.comparison_ran = true;
    for (uint32_t slot = 0; slot < draw.slot_count; ++slot) {
        const auto* mapped = static_cast<const uint8_t*>(readbacks[slot].mapped);
        rendered[slot].assign(mapped, mapped + target_bytes);
        const auto comparison =
            CompareCapturedDrawPixels(draw.rtv_after[slot], rendered[slot]);
        result.mrt_slot_match[slot] = comparison.exact;
        result.mrt_slot_mismatched[slot] = comparison.mismatched_pixels;
        result.mrt_slot_max_delta[slot] = comparison.max_delta;
        result.mrt_slot_reference[slot] = HashBytes(draw.rtv_after[slot]);
        result.mrt_slot_rendered[slot] = HashBytes(rendered[slot]);
        all_match = all_match && comparison.exact;
        all_changed = all_changed && result.mrt_slot_changed[slot];
        all_mismatch = all_mismatch && !comparison.exact;
        total_mismatched += comparison.mismatched_pixels;
        max_delta = (std::max)(max_delta, comparison.max_delta);
        if (slot == 0) {
            result.mrt_match0 = comparison.exact;
            result.mrt_mismatched0 = comparison.mismatched_pixels;
            result.mrt_max_delta0 = comparison.max_delta;
            result.mrt_reference0 = result.mrt_slot_reference[0];
            result.mrt_rendered0 = result.mrt_slot_rendered[0];
            result.reference_checksum = result.mrt_reference0;
            result.rendered_checksum = result.mrt_rendered0;
        } else if (slot == 1) {
            result.mrt_match1 = comparison.exact;
            result.mrt_mismatched1 = comparison.mismatched_pixels;
            result.mrt_max_delta1 = comparison.max_delta;
            result.mrt_reference1 = result.mrt_slot_reference[1];
            result.mrt_rendered1 = result.mrt_slot_rendered[1];
        }
    }
    result.pixels_match = all_match;
    result.rtv_changed = all_changed;
    result.max_delta = max_delta;
    result.mismatched_pixels = total_mismatched;
    if (control) {
        result.control_detected = all_mismatch;
        result.negative_control_detected = result.control_detected;
        result.success = result.pipeline_created && result.render_ok &&
                         result.control_detected;
        result.outcome = result.success ? "control-detected" : "control-failed";
        if (!result.success) {
            result.error = "MRT control did not change every target";
        }
    } else {
        result.success = result.pipeline_created && result.render_ok &&
                         result.pixels_match && result.rtv_changed;
        result.outcome = result.success ? "mrt-replayed" : "failed";
        if (!result.success) {
            result.error = "MRT replay did not match every captured target";
        }
    }
    result.note =
        "Synthetic " + std::to_string(draw.slot_count) +
        "-target MRT probe. The D3D11 app binds " +
        std::to_string(draw.slot_count) +
        " 640x360 RGBA8 RTVs and a matching pixel shader; the proxy captures "
        "all before/after planes. The Vulkan replay uploads them, renders one "
        "fullscreen triangle with matching MRT shaders, copies every attachment "
        "back and compares each target byte-for-byte. One synthetic draw, not a "
        "real-game G-buffer translator.";
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    cleanup();
    result.validation_error_count = instance->validation_error_count();
    return result;
}

CapturedDrawReplayResult RunCapturedInstancedReplay(
    const std::string& capture_dir, bool validation, int instance_override,
    int start_override, int gpu_index, int index_count_override,
    int vertex_count_override) {
    CapturedDrawReplayResult result;
    result.capture_dir = capture_dir;
    result.draw_type = "DrawInstanced";
    result.validation_requested = validation;

    const std::filesystem::path root = platform::WideFromUtf8(capture_dir);
    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        result.error = "manifest.txt is missing";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    const auto values = ParseTokens(manifest);
    const auto type = values.find("type");
    const bool indirect =
        type != values.end() &&
        (type->second == "DrawIndexedInstancedIndirect" ||
         type->second == "DrawInstancedIndirect");
    const bool indexed =
        type != values.end() &&
        (type->second == "DrawIndexedInstanced" ||
         type->second == "DrawIndexedInstancedIndirect");
    if (type == values.end() ||
        (!indirect && !indexed && type->second != "DrawInstanced")) {
        result.error =
            "capture is not a DrawInstanced/DrawIndexedInstanced(Indirect) capture";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    result.draw_type = type->second;
    result.indirect = indirect;
    uint32_t instances = 0;
    uint32_t start_instance = 0;
    uint32_t start_vertex = 0;
    uint32_t rtv_format = 0;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    uint32_t ib_format = 0;
    int32_t base_vertex = 0;
    if (!ParseU32(values, "draw_index", &result.draw_index) ||
        !ParseU32(values, "vertex_count", &result.vertex_count) ||
        !ParseU32(values, "start_vertex", &start_vertex) ||
        !ParseU32(values, "instances", &instances) ||
        !ParseU32(values, "start_instance", &start_instance) ||
        !ParseU32(values, "rtv_format", &rtv_format) ||
        !ParseU32(values, "rtv_width", &result.width) ||
        !ParseU32(values, "rtv_height", &result.height)) {
        result.error = "instanced capture is missing required fields";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    if (indexed) {
        if (!ParseU32(values, "index_count", &index_count) ||
            !ParseU32(values, "start_index", &start_index) ||
            !ParseI32(values, "base_vertex", &base_vertex) ||
            !ParseU32(values, "ib_format", &ib_format)) {
            result.error = "indexed instanced capture is missing index fields";
            result.outcome = "unsupported-instanced-capture";
            return result;
        }
    }
    uint32_t indirect_flag = 0;
    uint32_t indirect_bytes = 0;
    const uint32_t expected_indirect_bytes = indexed ? 20u : 16u;
    if (indirect) {
        if (!ParseU32(values, "indirect", &indirect_flag) ||
            !ParseU32(values, "indirect_bytes", &indirect_bytes) ||
            indirect_flag != 1 ||
            indirect_bytes != expected_indirect_bytes) {
            result.error =
                "indirect capture requires indirect=1 and a 16/20-byte argument buffer";
            result.outcome = "unsupported-instanced-capture";
            return result;
        }
    } else if (ParseU32(values, "indirect", &indirect_flag) &&
               indirect_flag != 0) {
        result.error = "indirect flag does not match the draw type";
        result.outcome = "unsupported-instanced-capture";
        return result;
    } else {
        uint32_t direct_indirect_bytes = 0;
        if (ParseU32(values, "indirect_bytes", &direct_indirect_bytes) &&
            direct_indirect_bytes != 0) {
            result.error = "indirect_bytes is nonzero for a direct capture";
            result.outcome = "unsupported-instanced-capture";
            return result;
        }
    }
    if (!indexed &&
        (result.vertex_count != 6 || start_vertex != 0)) {
        result.error =
            "instanced probe requires exactly six vertices and start_vertex 0";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    if (rtv_format != 28) {
        result.error = "instanced probe requires an RGBA8_UNORM target";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    if (instances == 0 || result.width == 0 || result.height == 0) {
        result.error = "instanced capture has an invalid extent or count";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    uint32_t rtv_samples = 0;
    uint32_t rtv_count = 0;
    uint32_t depth = 0;
    uint32_t blend = 0;
    uint32_t topology = 0;
    uint32_t scissor = 0;
    uint32_t vb_bytes = 0;
    uint32_t ib_bytes = 0;
    uint32_t input_elements = 0;
    uint32_t texture_ok = 0;
    uint32_t cull = 0;
    uint32_t fill = 0;
    uint32_t rtv_ok = 0;
    uint32_t write_mask = 0;
    uint32_t stencil = 0;
    uint32_t sample_mask = 0;
    if (!ParseU32(values, "rtv_samples", &rtv_samples) ||
        !ParseU32(values, "rtv_count", &rtv_count) ||
        !ParseU32(values, "depth", &depth) ||
        !ParseU32(values, "blend", &blend) ||
        !ParseU32(values, "topology", &topology) ||
        !ParseU32(values, "scissor", &scissor) ||
        !ParseU32(values, "vb_bytes", &vb_bytes) ||
        !ParseU32(values, "ib_bytes", &ib_bytes) ||
        !ParseU32(values, "input_elements", &input_elements) ||
        !ParseU32(values, "texture_ok", &texture_ok) ||
        !ParseU32(values, "cull", &cull) ||
        !ParseU32(values, "fill", &fill) ||
        !ParseU32(values, "rtv_ok", &rtv_ok) ||
        !ParseU32(values, "write_mask", &write_mask) ||
        !ParseU32(values, "stencil", &stencil) ||
        !ParseU32(values, "sample_mask", &sample_mask)) {
        result.error = "instanced capture is missing state fields";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    const auto zero_hash = [&](const char* key) {
        const auto it = values.find(key);
        if (it == values.end()) return false;
        try {
            size_t consumed = 0;
            const auto value = std::stoull(it->second, &consumed, 0);
            return consumed == it->second.size() && value == 0;
        } catch (...) {
            return false;
        }
    };
    if (!zero_hash("vs") || !zero_hash("ps")) {
        result.error = "instanced probe requires the synthetic shader pair";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    float vx = 0.0f, vy = 0.0f, vw = 0.0f, vh = 0.0f;
    const auto viewport = values.find("viewport");
    if (viewport == values.end() ||
        sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &vx, &vy, &vw,
                 &vh) != 4) {
        result.error = "instanced capture has no valid viewport";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    if (result.width != 640 || result.height != 360 || rtv_samples != 1 ||
        rtv_count != 1 || depth != 0 || blend != 0 || topology != 4 ||
        scissor != 0 || vb_bytes != 0 ||
        ib_bytes != (indexed ? index_count * 2u : 0u) ||
        ib_format != (indexed ? 57u : 0u) ||
        (indexed && (index_count != 6 || start_index != 0 ||
                     base_vertex != 0)) ||
        input_elements != 0 || texture_ok != 0 || cull != 1 || fill != 3 ||
        rtv_ok != 1 || write_mask != 15 || stencil != 0 ||
        sample_mask != 0xFFFFFFFFu || vx != 0.0f || vy != 0.0f ||
        vw != static_cast<float>(result.width) ||
        vh != static_cast<float>(result.height)) {
        result.error =
            "instanced capture state is not the supported synthetic probe";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    result.viewport_x = vx;
    result.viewport_y = vy;
    result.viewport_width = vw;
    result.viewport_height = vh;
    result.format = "R8G8B8A8_UNORM";
    result.rtv_samples = rtv_samples;
    result.start_index = indexed ? start_index : 0;
    result.base_vertex = indexed ? base_vertex : 0;
    result.start_vertex = indexed ? 0 : start_vertex;
    std::vector<uint8_t> indirect_args;
    if (indirect) {
        if (!ReadFile(root / "indirect_args.bin", &indirect_args) ||
            indirect_args.size() != expected_indirect_bytes) {
            result.error =
                "indirect_args.bin is missing or has the wrong size";
            result.outcome = "unsupported-instanced-capture";
            return result;
        }
        uint32_t recorded[5] = {};
        std::memcpy(recorded, indirect_args.data(),
                    expected_indirect_bytes);
        uint32_t expected_args[5] = {};
        size_t expected_count = 0;
        if (indexed) {
            expected_args[0] = index_count;
            expected_args[1] = instances;
            expected_args[2] = start_index;
            expected_args[3] = static_cast<uint32_t>(base_vertex);
            expected_args[4] = start_instance;
            expected_count = 5;
        } else {
            expected_args[0] = result.vertex_count;
            expected_args[1] = instances;
            expected_args[2] = start_vertex;
            expected_args[3] = start_instance;
            expected_count = 4;
        }
        if (!std::equal(recorded, recorded + expected_count, expected_args)) {
            result.error =
                "indirect_args.bin does not match the manifest draw arguments";
            result.outcome = "unsupported-instanced-capture";
            return result;
        }
        result.indirect_bytes = expected_indirect_bytes;
    }
    const uint32_t effective_index_count =
        index_count_override >= 0
            ? static_cast<uint32_t>(index_count_override)
            : index_count;
    if (index_count_override >= 0 &&
        (!indexed || !indirect || effective_index_count == 0 ||
         effective_index_count > index_count)) {
        result.error =
            "index-count override requires an index-indirect capture and must not exceed the captured index count";
        result.outcome = "instanced-replay-failed";
        return result;
    }
    const uint32_t effective_vertex_count =
        vertex_count_override >= 0
            ? static_cast<uint32_t>(vertex_count_override)
            : result.vertex_count;
    if (vertex_count_override >= 0 &&
        (indexed || !indirect || effective_vertex_count == 0 ||
         effective_vertex_count > result.vertex_count)) {
        result.error =
            "vertex-count override requires a non-indexed indirect capture and must not exceed the captured vertex count";
        result.outcome = "instanced-replay-failed";
        return result;
    }
    result.index_count = indexed ? effective_index_count : 0;
    if (!indexed) result.vertex_count = effective_vertex_count;
    const uint32_t instance_count =
        instance_override >= 0 ? static_cast<uint32_t>(instance_override)
                               : instances;
    const uint32_t first_instance =
        start_override >= 0 ? static_cast<uint32_t>(start_override)
                            : start_instance;
    if (instance_count == 0 || instance_count > 1024) {
        result.error = "instanced replay instance count is out of range";
        result.outcome = "instanced-replay-failed";
        return result;
    }
    if (indirect) {
        if (indexed && index_count_override >= 0) {
            std::memcpy(indirect_args.data(), &effective_index_count,
                        sizeof(effective_index_count));
        }
        if (!indexed && vertex_count_override >= 0) {
            std::memcpy(indirect_args.data(), &effective_vertex_count,
                        sizeof(effective_vertex_count));
        }
        if (instance_override >= 0) {
            std::memcpy(indirect_args.data() + 4, &instance_count,
                        sizeof(instance_count));
        }
        if (start_override >= 0) {
            std::memcpy(indirect_args.data() + (indexed ? 16u : 12u),
                        &first_instance, sizeof(first_instance));
        }
    }
    result.instance_count = instance_count;
    result.start_instance = first_instance;

    std::vector<uint8_t> index_data;
    if (indexed) {
        if (!ReadFile(root / "ib.bin", &index_data) ||
            index_data.size() != ib_bytes) {
            result.error = "ib.bin is missing or has the wrong size";
            result.outcome = "unsupported-instanced-capture";
            return result;
        }
        static const uint8_t kExpectedIndices[12] = {
            0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0};
        if (!std::equal(std::begin(kExpectedIndices),
                        std::end(kExpectedIndices), index_data.begin())) {
            result.error = "ib.bin is not the synthetic 0..5 index buffer";
            result.outcome = "unsupported-instanced-capture";
            return result;
        }
    }

    const size_t expected =
        static_cast<size_t>(result.width) * result.height * 4;
    std::vector<uint8_t> reference;
    if (!ReadFile(root / "rtv_after.bin", &reference) ||
        reference.size() != expected) {
        result.error = "rtv_after.bin is missing or has the wrong size";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    result.reference_available = true;
    result.reference_checksum =
        checksum::Fnv1a64(reference.data(), reference.size());
    std::vector<uint8_t> before;
    if (!ReadFile(root / "rtv_before.bin", &before) ||
        before.size() != expected) {
        result.error = "rtv_before.bin is missing or has the wrong size";
        result.outcome = "unsupported-instanced-capture";
        return result;
    }
    bool changed = false;
    for (size_t i = 0; i + 3 < reference.size(); i += 4) {
        if (reference[i] != 0 || reference[i + 1] != 0 ||
            reference[i + 2] != 0 || reference[i + 3] != 255) {
            changed = true;
            break;
        }
    }
    result.rtv_changed = changed;

    const std::vector<uint8_t> vs(
        vultra::shaders::instanced_probe_vert.begin(),
        vultra::shaders::instanced_probe_vert.end());
    const std::vector<uint8_t> ps(
        vultra::shaders::instanced_probe_frag.begin(),
        vultra::shaders::instanced_probe_frag.end());
    const auto render = RenderSpirv(vs, ps, "main", "main", validation,
                                    {0.0f, 0.0f, 0.0f, 1.0f}, {},
                                    result.width, result.height,
                                    result.vertex_count, instance_count,
                                    first_instance, gpu_index, index_data,
                                    result.index_count, result.start_index,
                                    base_vertex, indirect_args);
    result.vulkan_gpu = render.gpu_name;
    result.validation_enabled = render.validation_enabled;
    result.validation_note = render.validation_note;
    result.validation_error_count = render.validation_error_count;
    if (!render.error.empty() || render.pixels.size() != expected) {
        result.error = render.error.empty() ? "instanced Vulkan render failed"
                                            : render.error;
        result.outcome = "instanced-replay-failed";
        return result;
    }
    result.pipeline_created = true;
    result.render_ok = true;
    result.comparison_ran = true;
    uint32_t mismatched = 0;
    uint32_t max_delta = 0;
    for (size_t i = 0; i + 3 < reference.size(); i += 4) {
        bool differs = false;
        for (size_t c = 0; c < 4; ++c) {
            const uint32_t a = reference[i + c];
            const uint32_t b = render.pixels[i + c];
            const uint32_t delta = a > b ? a - b : b - a;
            max_delta = std::max(max_delta, delta);
            if (delta != 0) differs = true;
        }
        if (differs) ++mismatched;
    }
    result.mismatched_pixels = mismatched;
    result.max_delta = max_delta;
    result.rendered_checksum =
        checksum::Fnv1a64(render.pixels.data(), render.pixels.size());
    result.pixels_match =
        mismatched == 0 && result.reference_checksum == result.rendered_checksum;
    result.success = result.pixels_match;
    result.outcome = result.success ? "instanced-replay-validated"
                                    : "instanced-replay-mismatch";
    return result;
}

bool RenderCapturedDrawPixels(const std::string& capture_dir, std::vector<uint8_t>* pixels,
                              std::string* error) {
    if (pixels == nullptr) {
        if (error) *error = "null output buffer";
        return false;
    }
    CapturedDrawData draw;
    std::string load_error;
    if (!LoadCapturedDraw(capture_dir, &draw, &load_error)) {
        if (error) *error = load_error;
        return false;
    }
    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> ps_spirv;
    bool external = false;
    if (!LoadLiveShaderPairChecked(draw, &vs_spirv, &ps_spirv, &external, error)) {
        return false;
    }
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    const CapturedDrawRenderResult render = RenderCapturedDrawVulkan(
        draw, vs_spirv, ps_spirv, validation, nullptr, 0, 0, false, 0, false,
        nullptr, external);
    if (!render.render_ok || render.pixels.size() != draw.before.size()) {
        if (error) {
            *error = render.error.empty() ? "Vulkan replay failed" : render.error;
        }
        return false;
    }
    if (validation &&
        (!render.validation_enabled || LiveRenderLastValidationErrorCount() != 0)) {
        if (error) {
            *error = render.validation_enabled
                         ? "Vulkan validation reported errors in the live render"
                         : "Vulkan validation was requested but not enabled";
        }
        return false;
    }
    *pixels = render.pixels;
    return true;
}

bool SharedCaptureFormatMatches(uint32_t capture_format, uint32_t requested_format,
                                std::string* error) {
    if (requested_format != 28 && requested_format != 29) {
        if (error) {
            *error =
                "the shared path currently supports DXGI_FORMAT_R8G8B8A8_UNORM/SRGB";
        }
        return false;
    }
    if (capture_format != requested_format) {
        if (error) *error = "the shared texture format does not match the capture";
        return false;
    }
    return true;
}

bool RenderCapturedDrawToShared(const std::string& capture_dir, void* shared_handle,
                                uint32_t width, uint32_t height, uint32_t dxgi_format,
                                uint64_t adapter_luid, bool has_adapter_luid,
                                bool keyed_mutex, uint64_t* checksum, std::string* error) {
    if (shared_handle == nullptr || checksum == nullptr) {
        if (error) *error = "null shared texture or checksum output";
        return false;
    }
    if (dxgi_format != 28) {
        if (error) {
            *error =
                "the shared-texture path currently supports DXGI_FORMAT_R8G8B8A8_UNORM";
        }
        return false;
    }
    InitializeLiveRenderLog();
    CapturedDrawData draw;
    std::string load_error;
    if (!LoadCapturedDraw(capture_dir, &draw, &load_error)) {
        if (error) *error = load_error;
        return false;
    }
    if (draw.rtv_format != 28) {
        if (error) {
            *error = "the ABI 3 CPU shared path supports UNORM captures only";
        }
        return false;
    }
    if (draw.width != width || draw.height != height) {
        if (error) *error = "the shared texture extent does not match the captured draw";
        return false;
    }
    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> ps_spirv;
    bool external = false;
    if (!LoadLiveShaderPairChecked(draw, &vs_spirv, &ps_spirv, &external, error)) {
        return false;
    }
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    const CapturedDrawRenderResult render = RenderCapturedDrawVulkan(
        draw, vs_spirv, ps_spirv, validation, static_cast<HANDLE>(shared_handle),
        width, height, keyed_mutex, adapter_luid, has_adapter_luid, nullptr,
        external);
    if (!render.render_ok || !render.shared_texture_ok) {
        if (error) {
            *error = render.error.empty() ? "Vulkan shared-texture replay failed"
                                          : render.error;
        }
        return false;
    }
    if (validation &&
        (!render.validation_enabled || LiveRenderLastValidationErrorCount() != 0)) {
        if (error) {
            *error = render.validation_enabled
                         ? "Vulkan validation reported errors in the live render"
                         : "Vulkan validation was requested but not enabled";
        }
        return false;
    }
    *checksum = vultra::checksum::Fnv1a64(render.pixels.data(), render.pixels.size());
    return true;
}

bool RenderCapturedDrawToSharedGpuChecksum(
    const std::string& capture_dir, void* shared_handle, uint32_t width,
    uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, bool keyed_mutex, GpuChecksum* checksum,
    std::string* error) {
    if (shared_handle == nullptr || checksum == nullptr) {
        if (error) *error = "null shared texture or GPU checksum output";
        return false;
    }
    InitializeLiveRenderLog();
    CapturedDrawData draw;
    std::string load_error;
    if (!LoadCapturedDraw(capture_dir, &draw, &load_error)) {
        if (error) *error = load_error;
        return false;
    }
    if (!SharedCaptureFormatMatches(draw.rtv_format, dxgi_format, error)) {
        return false;
    }
    if (draw.width != width || draw.height != height) {
        if (error) *error = "the shared texture extent does not match the captured draw";
        return false;
    }
    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> ps_spirv;
    bool external = false;
    if (!LoadLiveShaderPairChecked(draw, &vs_spirv, &ps_spirv, &external, error)) {
        return false;
    }
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    GpuChecksum gpu_checksum;
    const CapturedDrawRenderResult render = RenderCapturedDrawVulkan(
        draw, vs_spirv, ps_spirv, validation, static_cast<HANDLE>(shared_handle),
        width, height, keyed_mutex, adapter_luid, has_adapter_luid, &gpu_checksum,
        external);
    if (!render.render_ok || !render.shared_texture_ok || !render.gpu_checksum_ok) {
        if (error) {
            *error = render.error.empty() ? "Vulkan GPU-checksum shared replay failed"
                                          : render.error;
        }
        return false;
    }
    if (validation &&
        (!render.validation_enabled || LiveRenderLastValidationErrorCount() != 0)) {
        if (error) {
            *error = render.validation_enabled
                         ? "Vulkan validation reported errors in the live render"
                         : "Vulkan validation was requested but not enabled";
        }
        return false;
    }
    *checksum = gpu_checksum;
    return true;
}

bool RenderCapturedDrawToSharedFlagged(
    const std::string& capture_dir, void* shared_handle, void* flag_handle,
    uint32_t width, uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, bool keyed_mutex, const GpuChecksum& expected,
    std::string* error) {
    if (shared_handle == nullptr || flag_handle == nullptr) {
        if (error) *error = "null shared color or flag texture";
        return false;
    }
    InitializeLiveRenderLog();
    CapturedDrawData draw;
    std::string load_error;
    if (!LoadCapturedDraw(capture_dir, &draw, &load_error)) {
        if (error) *error = load_error;
        return false;
    }
    if (!SharedCaptureFormatMatches(draw.rtv_format, dxgi_format, error)) {
        return false;
    }
    if (draw.width != width || draw.height != height) {
        if (error) *error = "the shared texture extent does not match the captured draw";
        return false;
    }
    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> ps_spirv;
    bool external = false;
    if (!LoadLiveShaderPairChecked(draw, &vs_spirv, &ps_spirv, &external, error)) {
        return false;
    }
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    const CapturedDrawRenderResult render = RenderCapturedDrawVulkan(
        draw, vs_spirv, ps_spirv, validation, static_cast<HANDLE>(shared_handle),
        width, height, keyed_mutex, adapter_luid, has_adapter_luid, nullptr,
        external, static_cast<HANDLE>(flag_handle), &expected);
    if (!render.render_ok || !render.shared_texture_ok ||
        !render.flag_texture_ok) {
        if (error) {
            *error = render.error.empty() ? "Vulkan flagged shared replay failed"
                                          : render.error;
        }
        return false;
    }
    if (validation &&
        (!render.validation_enabled || LiveRenderLastValidationErrorCount() != 0)) {
        if (error) {
            *error = render.validation_enabled
                         ? "Vulkan validation reported errors in the live render"
                         : "Vulkan validation was requested but not enabled";
        }
        return false;
    }
    return true;
}

bool RenderCapturedDrawToSharedFlaggedLiveBefore(
    const std::string& capture_dir, void* shared_handle, void* flag_handle,
    void* before_handle, uint32_t width, uint32_t height, uint32_t dxgi_format,
    uint64_t adapter_luid, bool has_adapter_luid, bool keyed_mutex,
    const GpuChecksum& expected, std::string* error) {
    if (shared_handle == nullptr || flag_handle == nullptr || before_handle == nullptr) {
        if (error) *error = "null shared color, flag or before texture";
        return false;
    }
    InitializeLiveRenderLog();
    CapturedDrawData draw;
    std::string load_error;
    if (!LoadCapturedDraw(capture_dir, &draw, &load_error)) {
        if (error) *error = load_error;
        return false;
    }
    if (!SharedCaptureFormatMatches(draw.rtv_format, dxgi_format, error)) {
        return false;
    }
    if (draw.width != width || draw.height != height) {
        if (error) *error = "the shared texture extent does not match the captured draw";
        return false;
    }
    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> ps_spirv;
    bool external = false;
    if (!LoadLiveShaderPairChecked(draw, &vs_spirv, &ps_spirv, &external, error)) {
        return false;
    }
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    const CapturedDrawRenderResult render = RenderCapturedDrawVulkan(
        draw, vs_spirv, ps_spirv, validation, static_cast<HANDLE>(shared_handle),
        width, height, keyed_mutex, adapter_luid, has_adapter_luid, nullptr,
        external, static_cast<HANDLE>(flag_handle), &expected,
        static_cast<HANDLE>(before_handle));
    if (!render.render_ok || !render.shared_texture_ok ||
        !render.flag_texture_ok) {
        if (error) {
            *error = render.error.empty() ? "Vulkan live-before flagged replay failed"
                                          : render.error;
        }
        return false;
    }
    if (validation &&
        (!render.validation_enabled || LiveRenderLastValidationErrorCount() != 0)) {
        if (error) {
            *error = render.validation_enabled
                         ? "Vulkan validation reported errors in the live render"
                         : "Vulkan validation was requested but not enabled";
        }
        return false;
    }
    return true;
}

bool RenderCapturedDrawToSharedFlaggedLiveResources(
    const std::string& capture_dir, void* shared_handle, void* flag_handle,
    void* before_handle, void* bundle_texture, uint32_t bundle_width,
    uint32_t bundle_height, uint32_t vb_offset, uint32_t vb_size,
    uint32_t ib_offset, uint32_t ib_size, uint32_t cb0_offset, uint32_t cb0_size,
    uint32_t cb1_offset, uint32_t cb1_size, uint32_t cb2_offset, uint32_t cb2_size,
    uint32_t width, uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, bool keyed_mutex, const GpuChecksum& expected,
    std::string* error) {
    if (shared_handle == nullptr || flag_handle == nullptr ||
        before_handle == nullptr || bundle_texture == nullptr) {
        if (error) *error = "null shared color, flag, before or bundle texture";
        return false;
    }
    InitializeLiveRenderLog();
    CapturedDrawData draw;
    std::string load_error;
    if (!LoadCapturedDraw(capture_dir, &draw, &load_error)) {
        if (error) *error = load_error;
        return false;
    }
    if (!SharedCaptureFormatMatches(draw.rtv_format, dxgi_format, error)) {
        return false;
    }
    if (draw.width != width || draw.height != height) {
        if (error) *error = "the shared texture extent does not match the captured draw";
        return false;
    }
    std::vector<uint8_t> vs_spirv;
    std::vector<uint8_t> ps_spirv;
    bool external = false;
    if (!LoadLiveShaderPairChecked(draw, &vs_spirv, &ps_spirv, &external, error)) {
        return false;
    }
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    LiveBufferOffsets offsets;
    offsets.bundle_size = static_cast<uint64_t>(bundle_width) * bundle_height;
    offsets.vb_offset = vb_offset;
    offsets.vb_size = vb_size;
    offsets.ib_offset = ib_offset;
    offsets.ib_size = ib_size;
    offsets.cb0_offset = cb0_offset;
    offsets.cb0_size = cb0_size;
    offsets.cb1_offset = cb1_offset;
    offsets.cb1_size = cb1_size;
    offsets.cb2_offset = cb2_offset;
    offsets.cb2_size = cb2_size;
    const CapturedDrawRenderResult render = RenderCapturedDrawVulkan(
        draw, vs_spirv, ps_spirv, validation, static_cast<HANDLE>(shared_handle),
        width, height, keyed_mutex, adapter_luid, has_adapter_luid, nullptr,
        external, static_cast<HANDLE>(flag_handle), &expected,
        static_cast<HANDLE>(before_handle), static_cast<HANDLE>(bundle_texture),
        bundle_width, bundle_height, &offsets);
    if (!render.render_ok || !render.shared_texture_ok ||
        !render.flag_texture_ok) {
        if (error) {
            *error = render.error.empty()
                         ? "Vulkan live-resources flagged replay failed"
                         : render.error;
        }
        return false;
    }
    if (validation &&
        (!render.validation_enabled || LiveRenderLastValidationErrorCount() != 0)) {
        if (error) {
            *error = render.validation_enabled
                         ? "Vulkan validation reported errors in the live render"
                         : "Vulkan validation was requested but not enabled";
        }
        return false;
    }
    return true;
}

static bool RenderCapturedDepthBackgroundToSharedLiveImpl(
    const std::string& capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, uint32_t width, uint32_t height,
    uint32_t dxgi_format, uint64_t adapter_luid, bool has_adapter_luid,
    const GpuChecksum& expected, const LiveDepthBundle* bundle,
    std::string* error) {
    if (color_handle == nullptr || flag_handle == nullptr ||
        before_handle == nullptr || depth_handle == nullptr) {
        if (error) *error = "null live depth color, flag, before or depth texture";
        return false;
    }
    InitializeLiveRenderLog();
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    LiveDepthHandles live;
    live.color = static_cast<HANDLE>(color_handle);
    live.flag = static_cast<HANDLE>(flag_handle);
    live.before = static_cast<HANDLE>(before_handle);
    live.depth = static_cast<HANDLE>(depth_handle);
    live.width = width;
    live.height = height;
    live.dxgi_format = dxgi_format;
    live.adapter_luid = adapter_luid;
    live.has_adapter_luid = has_adapter_luid;
    live.expected = &expected;
    live.bundle = bundle;
    const CapturedDrawReplayResult render =
        RunCapturedDepthBackgroundReplay(capture_dir, validation, false, 0, &live);
    if (!render.render_ok || !render.shared_texture_ok ||
        !render.flag_texture_ok) {
        if (error) {
            *error = render.error.empty() ? "Vulkan live depth replay failed"
                                          : render.error;
        }
        return false;
    }
    if (validation &&
        (!render.validation_enabled || !render.validation_messenger_active ||
         render.validation_error_count != 0)) {
        if (error) {
            *error = !render.validation_enabled
                         ? "Vulkan validation was requested but not enabled"
                         : (!render.validation_messenger_active
                                ? "Vulkan validation messenger is not active"
                                : "Vulkan validation reported errors in the live depth render");
        }
        return false;
    }
    return true;
}

bool RenderCapturedDepthBackgroundToSharedLive(
    const std::string& capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, uint32_t width, uint32_t height,
    uint32_t dxgi_format, uint64_t adapter_luid, bool has_adapter_luid,
    const GpuChecksum& expected, std::string* error) {
    return RenderCapturedDepthBackgroundToSharedLiveImpl(
        capture_dir, color_handle, flag_handle, before_handle, depth_handle,
        width, height, dxgi_format, adapter_luid, has_adapter_luid, expected,
        nullptr, error);
}

bool RenderCapturedDepthBackgroundToSharedLiveResources(
    const std::string& capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, void* bundle_texture,
    uint32_t bundle_width, uint32_t bundle_height, const uint32_t vb_offset[3],
    const uint32_t vb_size[3], const uint32_t vb_stride[3], uint32_t ib_offset,
    uint32_t ib_size, const uint32_t cb_offset[4], const uint32_t cb_size[4],
    uint32_t width, uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, const GpuChecksum& expected, std::string* error) {
    if (bundle_texture == nullptr || vb_offset == nullptr || vb_size == nullptr ||
        vb_stride == nullptr || cb_offset == nullptr || cb_size == nullptr) {
        if (error) *error = "null live depth bundle arguments";
        return false;
    }
    LiveDepthBundle bundle;
    bundle.texture = static_cast<HANDLE>(bundle_texture);
    bundle.width = bundle_width;
    bundle.height = bundle_height;
    for (int i = 0; i < 3; ++i) {
        bundle.vb_offset[i] = vb_offset[i];
        bundle.vb_size[i] = vb_size[i];
        bundle.vb_stride[i] = vb_stride[i];
    }
    bundle.ib_offset = ib_offset;
    bundle.ib_size = ib_size;
    for (int i = 0; i < 4; ++i) {
        bundle.cb_offset[i] = cb_offset[i];
        bundle.cb_size[i] = cb_size[i];
    }
    return RenderCapturedDepthBackgroundToSharedLiveImpl(
        capture_dir, color_handle, flag_handle, before_handle, depth_handle,
        width, height, dxgi_format, adapter_luid, has_adapter_luid, expected,
        &bundle, error);
}



bool RenderCapturedDepthBackgroundToSharedLiveReference(
    const std::string& capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, void* reference_handle,
    void* bundle_texture, uint32_t bundle_width, uint32_t bundle_height,
    const uint32_t vb_offset[3], const uint32_t vb_size[3],
    const uint32_t vb_stride[3], uint32_t ib_offset, uint32_t ib_size,
    const uint32_t cb_offset[4], const uint32_t cb_size[4], uint32_t width,
    uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, std::string* error) {
    InitializeLiveRenderLog();
    if (bundle_texture == nullptr || reference_handle == nullptr ||
        vb_offset == nullptr || vb_size == nullptr || vb_stride == nullptr ||
        cb_offset == nullptr || cb_size == nullptr) {
        if (error) *error = "null live reference/bundle arguments";
        return false;
    }
    LiveDepthBundle bundle;
    bundle.texture = static_cast<HANDLE>(bundle_texture);
    bundle.width = bundle_width;
    bundle.height = bundle_height;
    for (int i = 0; i < 3; ++i) {
        bundle.vb_offset[i] = vb_offset[i];
        bundle.vb_size[i] = vb_size[i];
        bundle.vb_stride[i] = vb_stride[i];
    }
    bundle.ib_offset = ib_offset;
    bundle.ib_size = ib_size;
    for (int i = 0; i < 4; ++i) {
        bundle.cb_offset[i] = cb_offset[i];
        bundle.cb_size[i] = cb_size[i];
    }
    LiveDepthHandles live;
    live.color = static_cast<HANDLE>(color_handle);
    live.flag = static_cast<HANDLE>(flag_handle);
    live.before = static_cast<HANDLE>(before_handle);
    live.depth = static_cast<HANDLE>(depth_handle);
    live.reference = static_cast<HANDLE>(reference_handle);
    live.width = width;
    live.height = height;
    live.dxgi_format = dxgi_format;
    live.adapter_luid = adapter_luid;
    live.has_adapter_luid = has_adapter_luid;
    const GpuChecksum unused{};
    live.expected = &unused;
    live.bundle = &bundle;
    wchar_t validation_text[8] = {};
    const DWORD validation_length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    const CapturedDrawReplayResult render =
        RunCapturedDepthBackgroundReplay(capture_dir, validation, false, 0, &live);
    if (!render.render_ok || !render.shared_texture_ok ||
        !render.flag_texture_ok) {
        if (error) {
            *error = render.error.empty() ? "Vulkan live reference replay failed"
                                          : render.error;
        }
        return false;
    }
    if (validation &&
        (!render.validation_enabled || !render.validation_messenger_active ||
         render.validation_error_count != 0)) {
        if (error) {
            *error = !render.validation_enabled
                         ? "Vulkan validation was requested but not enabled"
                         : (!render.validation_messenger_active
                                ? "Vulkan validation messenger is not active"
                                : "Vulkan validation reported errors in the live reference");
        }
        return false;
    }
    return true;
}

bool ProbeLiveDepthKmtImport(void* depth_handle, uint32_t width, uint32_t height,
                             uint64_t adapter_luid, bool has_adapter_luid,
                             std::string* error) {
    if (depth_handle == nullptr || width == 0 || height == 0) {
        if (error) *error = "invalid KMT depth probe arguments";
        return false;
    }
    InitializeLiveRenderLog();
    vk::Loader loader;
    if (!loader.Initialize(error)) return false;
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, error);
    if (!instance) return false;
    const auto gpus = instance->EnumerateGpus(error);
    const gpu::GpuInfo* selected = nullptr;
    for (const auto& gpu : gpus) {
        if (has_adapter_luid &&
            (!gpu.has_device_luid || gpu.device_luid != adapter_luid)) {
            continue;
        }
        if (gpu.usable_for_benchmark()) {
            selected = &gpu;
            break;
        }
    }
    if (selected == nullptr) {
        if (error) *error = "no usable Vulkan GPU for the KMT depth probe";
        return false;
    }
    auto device = vk::Device::Create(loader, *selected, validation, error, true, false,
                                     false, false, false);
    if (!device) return false;
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();
    const VkFormat format = VK_FORMAT_D32_SFLOAT_S8_UINT;

    VkPhysicalDeviceExternalImageFormatInfo external_format{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
    external_format.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    VkPhysicalDeviceImageFormatInfo2 format_info{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    format_info.format = format;
    format_info.type = VK_IMAGE_TYPE_2D;
    format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    format_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    format_info.pNext = &external_format;
    VkExternalImageFormatProperties external_properties{
        VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 properties{
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    properties.pNext = &external_properties;
    const auto get_format_properties =
        instance->loader().functions().vkGetPhysicalDeviceImageFormatProperties2;
    if (get_format_properties == nullptr) {
        if (error) *error =
            "vkGetPhysicalDeviceImageFormatProperties2 is unavailable";
        return false;
    }
    const VkResult format_result = get_format_properties(
        selected->physical_device, &format_info, &properties);
    if (format_result != VK_SUCCESS ||
        (external_properties.externalMemoryProperties.externalMemoryFeatures &
         VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
        if (error) *error = "KMT depth image is not importable";
        return false;
    }
    VkExternalMemoryImageCreateInfo external_image{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external_image.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.pNext = &external_image;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {width, height, 1};
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage image = VK_NULL_HANDLE;
    if (fn.vkCreateImage(handle, &image_info, nullptr, &image) != VK_SUCCESS) {
        if (error) *error = "vkCreateImage failed for the KMT depth probe";
        return false;
    }
    VkMemoryRequirements requirements{};
    fn.vkGetImageMemoryRequirements(handle, image, &requirements);
    const auto get_handle_properties =
        reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            fn.vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR"));
    if (get_handle_properties == nullptr) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkGetMemoryWin32HandlePropertiesKHR is unavailable";
        return false;
    }
    VkMemoryWin32HandlePropertiesKHR handle_properties{
        VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
    const VkResult handle_result = get_handle_properties(
        handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT, depth_handle,
        &handle_properties);
    if (handle_result != VK_SUCCESS) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) {
            *error = "vkGetMemoryWin32HandlePropertiesKHR failed for the KMT depth probe (VkResult " +
                     std::to_string(static_cast<int>(handle_result)) + ")";
        }
        return false;
    }
    const uint32_t compatible_types =
        requirements.memoryTypeBits & handle_properties.memoryTypeBits;
    uint32_t memory_type = device->FindMemoryType(
        compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == UINT32_MAX) {
        memory_type = device->FindMemoryType(compatible_types, 0);
    }
    if (memory_type == UINT32_MAX) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "no compatible memory type for the KMT depth probe";
        return false;
    }
    VkMemoryDedicatedAllocateInfo dedicated{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = image;
    VkImportMemoryWin32HandleInfoKHR import{
        VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    import.handle = depth_handle;
    import.pNext = &dedicated;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memory_type;
    allocate.pNext = &import;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (fn.vkAllocateMemory(handle, &allocate, nullptr, &memory) != VK_SUCCESS) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkAllocateMemory failed for the KMT depth probe";
        return false;
    }
    const VkResult bind_result = fn.vkBindImageMemory(handle, image, memory, 0);
    if (bind_result != VK_SUCCESS) {
        fn.vkFreeMemory(handle, memory, nullptr);
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkBindImageMemory failed for the KMT depth probe";
        return false;
    }

    // Import/bind alone does not prove the image can be transitioned from the
    // D3D11-implied GENERAL layout or copied. Create an internal D32S8 target,
    // transition the KMT image, copy both aspects and submit. This still does
    // not check content or use it as a depth attachment.
    VkImage internal = VK_NULL_HANDLE;
    VkDeviceMemory internal_memory = VK_NULL_HANDLE;
    const auto release_images = [&]() {
        if (internal_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, internal_memory, nullptr);
            internal_memory = VK_NULL_HANDLE;
        }
        if (internal != VK_NULL_HANDLE) {
            fn.vkDestroyImage(handle, internal, nullptr);
            internal = VK_NULL_HANDLE;
        }
        fn.vkFreeMemory(handle, memory, nullptr);
        fn.vkDestroyImage(handle, image, nullptr);
    };
    VkImageCreateInfo internal_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    internal_info.imageType = VK_IMAGE_TYPE_2D;
    internal_info.format = format;
    internal_info.extent = {width, height, 1};
    internal_info.mipLevels = 1;
    internal_info.arrayLayers = 1;
    internal_info.samples = VK_SAMPLE_COUNT_1_BIT;
    internal_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    internal_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    internal_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    internal_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (fn.vkCreateImage(handle, &internal_info, nullptr, &internal) != VK_SUCCESS) {
        release_images();
        if (error) *error = "vkCreateImage failed for the internal depth copy";
        return false;
    }
    VkMemoryRequirements internal_requirements{};
    fn.vkGetImageMemoryRequirements(handle, internal, &internal_requirements);
    const uint32_t internal_type = device->FindMemoryType(
        internal_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (internal_type == UINT32_MAX) {
        release_images();
        if (error) *error = "no device-local memory type for the internal depth copy";
        return false;
    }
    VkMemoryDedicatedAllocateInfo internal_dedicated{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    internal_dedicated.image = internal;
    VkMemoryAllocateInfo internal_allocate{
        VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    internal_allocate.allocationSize = internal_requirements.size;
    internal_allocate.memoryTypeIndex = internal_type;
    internal_allocate.pNext = &internal_dedicated;
    if (fn.vkAllocateMemory(handle, &internal_allocate, nullptr, &internal_memory) !=
        VK_SUCCESS) {
        release_images();
        if (error) *error = "vkAllocateMemory failed for the internal depth copy";
        return false;
    }
    if (fn.vkBindImageMemory(handle, internal, internal_memory, 0) != VK_SUCCESS) {
        release_images();
        if (error) *error = "vkBindImageMemory failed for the internal depth copy";
        return false;
    }
    VkCommandBuffer command = device->AllocateCommandBuffer(error);
    VkFence fence = command ? device->CreateFence(false, error) : VK_NULL_HANDLE;
    if (command == VK_NULL_HANDLE || fence == VK_NULL_HANDLE) {
        if (command != VK_NULL_HANDLE) device->FreeCommandBuffer(command);
        if (fence != VK_NULL_HANDLE) fn.vkDestroyFence(handle, fence, nullptr);
        release_images();
        if (error && error->empty()) *error = "KMT depth copy command/fence creation failed";
        return false;
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    const VkImageSubresourceRange depth_range{
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier to_source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_source.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_source.image = image;
    to_source.subresourceRange = depth_range;
    to_source.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    to_source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    to_source.srcAccessMask = 0;
    to_source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                            1, &to_source);
    VkImageMemoryBarrier to_destination{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_destination.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_destination.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_destination.image = internal;
    to_destination.subresourceRange = depth_range;
    to_destination.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_destination.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_destination.srcAccessMask = 0;
    to_destination.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                            1, &to_destination);
    VkImageCopy copy{};
    copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
                                     VK_IMAGE_ASPECT_STENCIL_BIT;
    copy.srcSubresource.mipLevel = 0;
    copy.srcSubresource.baseArrayLayer = 0;
    copy.srcSubresource.layerCount = 1;
    copy.dstSubresource = copy.srcSubresource;
    copy.extent = {width, height, 1};
    fn.vkCmdCopyImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, internal,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    VkImageMemoryBarrier to_attachment{
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_attachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_attachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_attachment.image = internal;
    to_attachment.subresourceRange = depth_range;
    to_attachment.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_attachment.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    to_attachment.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_attachment.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                            0, 0, nullptr, 0, nullptr, 1, &to_attachment);
    fn.vkEndCommandBuffer(command);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    const VkResult wait_result =
        submit_result == VK_SUCCESS
            ? fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX)
            : submit_result;
    if (submit_result != VK_SUCCESS || wait_result != VK_SUCCESS) {
        // Do not release the imported allocation while a submit may still be
        // in flight; wait for the device first (best effort on device loss).
        fn.vkDeviceWaitIdle(handle);
        device->FreeCommandBuffer(command);
        fn.vkDestroyFence(handle, fence, nullptr);
        release_images();
        if (error) *error = "KMT depth layout transition/copy submit failed";
        return false;
    }
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    release_images();
    if (validation &&
        (!instance->validation_enabled() ||
         !instance->debug_messenger_active() ||
         instance->validation_error_count() != 0)) {
        if (error) {
            *error = !instance->validation_enabled()
                         ? "Vulkan validation was requested but not enabled"
                         : (!instance->debug_messenger_active()
                                ? "Vulkan validation messenger is not active"
                                : "Vulkan validation reported errors in the KMT depth copy");
        }
        return false;
    }
    return true;
}

bool DxgiColorFormatToVk(uint32_t dxgi_format, uint32_t* vk_format) {
    if (vk_format == nullptr) return false;
    switch (dxgi_format) {
    case 28: // DXGI_FORMAT_R8G8B8A8_UNORM
        *vk_format = VK_FORMAT_R8G8B8A8_UNORM;
        return true;
    case 29: // DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
        *vk_format = VK_FORMAT_R8G8B8A8_SRGB;
        return true;
    case 87: // DXGI_FORMAT_B8G8R8A8_UNORM
        *vk_format = VK_FORMAT_B8G8R8A8_UNORM;
        return true;
    case 88: // DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
        *vk_format = VK_FORMAT_B8G8R8A8_SRGB;
        return true;
    default:
        return false;
    }
}

bool ProbeLiveColorKmtImport(void* color_handle, uint32_t width, uint32_t height,
                             uint32_t dxgi_format, uint64_t adapter_luid,
                             bool has_adapter_luid, GpuChecksum* checksum,
                             std::string* error) {
    if (color_handle == nullptr || width == 0 || height == 0 || checksum == nullptr) {
        if (error) *error = "invalid KMT color probe arguments";
        return false;
    }
    if (width > 16384 || height > 16384 ||
        static_cast<size_t>(width) >
            (SIZE_MAX / 4) / static_cast<size_t>(height)) {
        if (error) *error = "KMT color dimensions are too large";
        return false;
    }
    uint32_t vk_format_value = 0;
    if (!DxgiColorFormatToVk(dxgi_format, &vk_format_value)) {
        if (error) *error = "unsupported KMT color format";
        return false;
    }
    const VkFormat format = static_cast<VkFormat>(vk_format_value);
    InitializeLiveRenderLog();
    vk::Loader loader;
    if (!loader.Initialize(error)) return false;
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation =
        validation_length == 1 && validation_text[0] == L'1';
    vk::Instance::Options options;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    auto instance = vk::Instance::Create(loader, options, error);
    if (!instance) return false;
    const auto gpus = instance->EnumerateGpus(error);
    const gpu::GpuInfo* selected = nullptr;
    for (const auto& gpu : gpus) {
        if (has_adapter_luid &&
            (!gpu.has_device_luid || gpu.device_luid != adapter_luid)) {
            continue;
        }
        if (gpu.usable_for_benchmark()) {
            selected = &gpu;
            break;
        }
    }
    if (selected == nullptr) {
        if (error) *error = "no usable Vulkan GPU for the KMT color probe";
        return false;
    }
    auto device = vk::Device::Create(loader, *selected, validation, error, true, false,
                                     false, false, false);
    if (!device) return false;
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();

    VkPhysicalDeviceExternalImageFormatInfo external_format{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
    external_format.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    VkPhysicalDeviceImageFormatInfo2 format_info{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    format_info.format = format;
    format_info.type = VK_IMAGE_TYPE_2D;
    format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    format_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    format_info.pNext = &external_format;
    VkExternalImageFormatProperties external_properties{
        VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 properties{
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    properties.pNext = &external_properties;
    const auto get_format_properties =
        instance->loader().functions().vkGetPhysicalDeviceImageFormatProperties2;
    if (get_format_properties == nullptr) {
        if (error) *error =
            "vkGetPhysicalDeviceImageFormatProperties2 is unavailable";
        return false;
    }
    const VkResult format_result = get_format_properties(
        selected->physical_device, &format_info, &properties);
    if (format_result != VK_SUCCESS ||
        (external_properties.externalMemoryProperties.externalMemoryFeatures &
         VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
        if (error) *error = "KMT color image is not importable";
        return false;
    }
    VkExternalMemoryImageCreateInfo external_image{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external_image.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.pNext = &external_image;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {width, height, 1};
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage image = VK_NULL_HANDLE;
    if (fn.vkCreateImage(handle, &image_info, nullptr, &image) != VK_SUCCESS) {
        if (error) *error = "vkCreateImage failed for the KMT color probe";
        return false;
    }
    VkMemoryRequirements requirements{};
    fn.vkGetImageMemoryRequirements(handle, image, &requirements);
    const auto get_handle_properties =
        reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            fn.vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR"));
    if (get_handle_properties == nullptr) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkGetMemoryWin32HandlePropertiesKHR is unavailable";
        return false;
    }
    VkMemoryWin32HandlePropertiesKHR handle_properties{
        VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
    const VkResult handle_result = get_handle_properties(
        handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT, color_handle,
        &handle_properties);
    if (handle_result != VK_SUCCESS) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) {
            *error = "vkGetMemoryWin32HandlePropertiesKHR failed for the KMT color probe (VkResult " +
                     std::to_string(static_cast<int>(handle_result)) + ")";
        }
        return false;
    }
    const uint32_t compatible_types =
        requirements.memoryTypeBits & handle_properties.memoryTypeBits;
    uint32_t memory_type = device->FindMemoryType(
        compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == UINT32_MAX) {
        memory_type = device->FindMemoryType(compatible_types, 0);
    }
    if (memory_type == UINT32_MAX) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "no compatible memory type for the KMT color probe";
        return false;
    }
    VkMemoryDedicatedAllocateInfo dedicated{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = image;
    VkImportMemoryWin32HandleInfoKHR import{
        VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    import.handle = color_handle;
    import.pNext = &dedicated;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memory_type;
    allocate.pNext = &import;
    VkDeviceMemory image_memory = VK_NULL_HANDLE;
    if (fn.vkAllocateMemory(handle, &allocate, nullptr, &image_memory) != VK_SUCCESS) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkAllocateMemory failed for the KMT color probe";
        return false;
    }
    if (fn.vkBindImageMemory(handle, image, image_memory, 0) != VK_SUCCESS) {
        fn.vkFreeMemory(handle, image_memory, nullptr);
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkBindImageMemory failed for the KMT color probe";
        return false;
    }

    const VkDeviceSize pixel_bytes =
        static_cast<VkDeviceSize>(width) * height * 4;
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = pixel_bytes;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer readback = VK_NULL_HANDLE;
    VkDeviceMemory readback_memory = VK_NULL_HANDLE;
    bool coherent = true;
    const auto release = [&]() {
        if (readback_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, readback_memory, nullptr);
            readback_memory = VK_NULL_HANDLE;
        }
        if (readback != VK_NULL_HANDLE) {
            fn.vkDestroyBuffer(handle, readback, nullptr);
            readback = VK_NULL_HANDLE;
        }
        fn.vkFreeMemory(handle, image_memory, nullptr);
        fn.vkDestroyImage(handle, image, nullptr);
    };
    if (fn.vkCreateBuffer(handle, &buffer_info, nullptr, &readback) != VK_SUCCESS) {
        release();
        if (error) *error = "vkCreateBuffer failed for the KMT color readback";
        return false;
    }
    VkMemoryRequirements buffer_requirements{};
    fn.vkGetBufferMemoryRequirements(handle, readback, &buffer_requirements);
    uint32_t buffer_type = device->FindMemoryType(
        buffer_requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (buffer_type == UINT32_MAX) {
        coherent = false;
        buffer_type = device->FindMemoryType(
            buffer_requirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    }
    if (buffer_type == UINT32_MAX) {
        release();
        if (error) *error = "no host-visible memory type for the KMT color readback";
        return false;
    }
    VkMemoryAllocateInfo buffer_allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    buffer_allocate.allocationSize = buffer_requirements.size;
    buffer_allocate.memoryTypeIndex = buffer_type;
    if (fn.vkAllocateMemory(handle, &buffer_allocate, nullptr, &readback_memory) !=
        VK_SUCCESS) {
        release();
        if (error) *error = "vkAllocateMemory failed for the KMT color readback";
        return false;
    }
    if (fn.vkBindBufferMemory(handle, readback, readback_memory, 0) != VK_SUCCESS) {
        release();
        if (error) *error = "vkBindBufferMemory failed for the KMT color readback";
        return false;
    }
    VkCommandBuffer command = device->AllocateCommandBuffer(error);
    VkFence fence = command ? device->CreateFence(false, error) : VK_NULL_HANDLE;
    if (command == VK_NULL_HANDLE || fence == VK_NULL_HANDLE) {
        if (command != VK_NULL_HANDLE) device->FreeCommandBuffer(command);
        if (fence != VK_NULL_HANDLE) fn.vkDestroyFence(handle, fence, nullptr);
        release();
        if (error && error->empty()) *error = "KMT color command/fence creation failed";
        return false;
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    const VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier to_source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_source.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_source.image = image;
    to_source.subresourceRange = color_range;
    to_source.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    to_source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    to_source.srcAccessMask = 0;
    to_source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                            1, &to_source);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.mipLevel = 0;
    copy.imageSubresource.baseArrayLayer = 0;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {width, height, 1};
    fn.vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              readback, 1, &copy);
    fn.vkEndCommandBuffer(command);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    const VkResult wait_result =
        submit_result == VK_SUCCESS
            ? fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX)
            : submit_result;
    if (submit_result != VK_SUCCESS || wait_result != VK_SUCCESS) {
        fn.vkDeviceWaitIdle(handle);
        device->FreeCommandBuffer(command);
        fn.vkDestroyFence(handle, fence, nullptr);
        release();
        if (error) *error = "KMT color copy submit failed";
        return false;
    }
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    void* mapped = nullptr;
    if (fn.vkMapMemory(handle, readback_memory, 0, pixel_bytes, 0, &mapped) !=
        VK_SUCCESS || mapped == nullptr) {
        release();
        if (error) *error = "vkMapMemory failed for the KMT color readback";
        return false;
    }
    if (!coherent) {
        const auto invalidate =
            reinterpret_cast<PFN_vkInvalidateMappedMemoryRanges>(
                fn.vkGetDeviceProcAddr(handle, "vkInvalidateMappedMemoryRanges"));
        if (invalidate == nullptr) {
            fn.vkUnmapMemory(handle, readback_memory);
            release();
            if (error) *error = "vkInvalidateMappedMemoryRanges is unavailable";
            return false;
        }
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory = readback_memory;
        range.offset = 0;
        range.size = VK_WHOLE_SIZE;
        const VkResult invalidate_result = invalidate(handle, 1, &range);
        if (invalidate_result != VK_SUCCESS) {
            fn.vkUnmapMemory(handle, readback_memory);
            release();
            if (error) {
                *error = "vkInvalidateMappedMemoryRanges failed for the KMT color readback (VkResult " +
                         std::to_string(static_cast<int>(invalidate_result)) + ")";
            }
            return false;
        }
    }
    *checksum = ComputeGpuChecksum(static_cast<const uint8_t*>(mapped),
                                   static_cast<size_t>(pixel_bytes));
    fn.vkUnmapMemory(handle, readback_memory);
    release();
    if (validation &&
        (!instance->validation_enabled() ||
         !instance->debug_messenger_active() ||
         instance->validation_error_count() != 0)) {
        if (error) {
            *error = !instance->validation_enabled()
                         ? "Vulkan validation was requested but not enabled"
                         : (!instance->debug_messenger_active()
                                ? "Vulkan validation messenger is not active"
                                : "Vulkan validation reported errors in the KMT color copy");
        }
        return false;
    }
    return true;
}

bool RenderCapturedApertureSpriteToKmt(
    const std::string& capture_dir, void* color_handle, uint32_t width,
    uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, GpuChecksum* checksum, std::string* error) {
    if (color_handle == nullptr || width == 0 || height == 0 ||
        checksum == nullptr) {
        if (error) *error = "invalid Aperture sprite-to-KMT arguments";
        return false;
    }
    uint32_t vk_format_value = 0;
    if (!DxgiColorFormatToVk(dxgi_format, &vk_format_value)) {
        if (error) *error = "unsupported Aperture sprite format";
        return false;
    }
    wchar_t validation_text[8] = {};
    const DWORD validation_length =
        GetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_VALIDATION", validation_text, 8);
    const bool validation_requested =
        validation_length == 1 && validation_text[0] == L'1';
    wchar_t control_text[8] = {};
    const DWORD control_length = GetEnvironmentVariableW(
        L"VULTRA_LIVE_RENDER_APERTURE_SPRITE_WRONG", control_text, 8);
    const bool control = control_length == 1 && control_text[0] == L'1';
    InitializeLiveRenderLog();
    CapturedDrawReplayResult replay = RunCapturedApertureSpriteReplay(
        capture_dir, validation_requested, control, -1, adapter_luid,
        has_adapter_luid);
    log::Write(log::Level::Info, "vulkan",
               std::string("aperture sprite replay gpu=") + replay.vulkan_gpu +
                   " control=" + (control ? "1" : "0") +
                   " validation_enabled=" +
                   (replay.validation_enabled ? "1" : "0") +
                   " messenger=" +
                   (replay.validation_messenger_active ? "1" : "0") +
                   " validation_errors=" +
                   std::to_string(replay.validation_error_count));
    if (!replay.success || replay.rendered_pixels.empty()) {
        if (error) {
            *error = replay.error.empty()
                         ? "Aperture sprite replay produced no pixels"
                         : replay.error;
        }
        return false;
    }
    if (!replay.validation_clean) {
        if (error) *error = "Aperture sprite replay validation was not clean";
        return false;
    }
    if (replay.width != width || replay.height != height ||
        replay.rendered_pixels.size() !=
            static_cast<size_t>(width) * height * 4) {
        if (error) *error = "Aperture sprite replay extent mismatch";
        return false;
    }
    const VkFormat format = static_cast<VkFormat>(vk_format_value);
    InitializeLiveRenderLog();
    vk::Loader loader;
    if (!loader.Initialize(error)) return false;
    vk::Instance::Options options;
    options.enable_validation = validation_requested;
    options.enable_debug_messages = validation_requested;
    auto instance = vk::Instance::Create(loader, options, error);
    if (!instance) return false;
    const auto gpus = instance->EnumerateGpus(error);
    const gpu::GpuInfo* selected = nullptr;
    for (const auto& gpu : gpus) {
        if (has_adapter_luid &&
            (!gpu.has_device_luid || gpu.device_luid != adapter_luid)) {
            continue;
        }
        if (gpu.usable_for_benchmark()) {
            selected = &gpu;
            break;
        }
    }
    if (selected == nullptr) {
        if (error) *error = "no usable Vulkan GPU for Aperture sprite-to-KMT";
        return false;
    }
    auto device = vk::Device::Create(loader, *selected, validation_requested,
                                     error, true, false, false, false, false);
    if (!device) return false;
    const auto& fn = device->fn();
    const VkDevice handle = device->handle();

    VkPhysicalDeviceExternalImageFormatInfo external_format{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
    external_format.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    VkPhysicalDeviceImageFormatInfo2 format_info{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    format_info.format = format;
    format_info.type = VK_IMAGE_TYPE_2D;
    format_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    format_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    format_info.pNext = &external_format;
    VkExternalImageFormatProperties external_properties{
        VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 properties{
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    properties.pNext = &external_properties;
    const auto get_format_properties =
        instance->loader().functions().vkGetPhysicalDeviceImageFormatProperties2;
    if (get_format_properties == nullptr) {
        if (error) *error =
            "vkGetPhysicalDeviceImageFormatProperties2 is unavailable";
        return false;
    }
    const VkResult format_result = get_format_properties(
        selected->physical_device, &format_info, &properties);
    if (format_result != VK_SUCCESS ||
        (external_properties.externalMemoryProperties.externalMemoryFeatures &
         VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
        if (error) *error = "KMT sprite image is not importable";
        return false;
    }
    VkExternalMemoryImageCreateInfo external_image{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external_image.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.pNext = &external_image;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {width, height, 1};
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage image = VK_NULL_HANDLE;
    if (fn.vkCreateImage(handle, &image_info, nullptr, &image) != VK_SUCCESS) {
        if (error) *error = "vkCreateImage failed for the Aperture sprite target";
        return false;
    }
    VkMemoryRequirements requirements{};
    fn.vkGetImageMemoryRequirements(handle, image, &requirements);
    const auto get_handle_properties =
        reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            fn.vkGetDeviceProcAddr(handle, "vkGetMemoryWin32HandlePropertiesKHR"));
    if (get_handle_properties == nullptr) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkGetMemoryWin32HandlePropertiesKHR is unavailable";
        return false;
    }
    VkMemoryWin32HandlePropertiesKHR handle_properties{
        VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
    const VkResult handle_result = get_handle_properties(
        handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT, color_handle,
        &handle_properties);
    if (handle_result != VK_SUCCESS) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) {
            *error = "vkGetMemoryWin32HandlePropertiesKHR failed for the Aperture sprite target (VkResult " +
                     std::to_string(static_cast<int>(handle_result)) + ")";
        }
        return false;
    }
    const uint32_t compatible_types =
        requirements.memoryTypeBits & handle_properties.memoryTypeBits;
    uint32_t memory_type = device->FindMemoryType(
        compatible_types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == UINT32_MAX) {
        memory_type = device->FindMemoryType(compatible_types, 0);
    }
    if (memory_type == UINT32_MAX) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "no compatible memory type for the Aperture sprite target";
        return false;
    }
    VkMemoryDedicatedAllocateInfo dedicated{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = image;
    VkImportMemoryWin32HandleInfoKHR import{
        VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT;
    import.handle = color_handle;
    import.pNext = &dedicated;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memory_type;
    allocate.pNext = &import;
    VkDeviceMemory image_memory = VK_NULL_HANDLE;
    if (fn.vkAllocateMemory(handle, &allocate, nullptr, &image_memory) != VK_SUCCESS) {
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkAllocateMemory failed for the Aperture sprite target";
        return false;
    }
    if (fn.vkBindImageMemory(handle, image, image_memory, 0) != VK_SUCCESS) {
        fn.vkFreeMemory(handle, image_memory, nullptr);
        fn.vkDestroyImage(handle, image, nullptr);
        if (error) *error = "vkBindImageMemory failed for the Aperture sprite target";
        return false;
    }

    const VkDeviceSize pixel_bytes =
        static_cast<VkDeviceSize>(width) * height * 4;
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = pixel_bytes;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer upload = VK_NULL_HANDLE;
    VkDeviceMemory upload_memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    const auto release = [&]() {
        if (upload_memory != VK_NULL_HANDLE) {
            fn.vkFreeMemory(handle, upload_memory, nullptr);
            upload_memory = VK_NULL_HANDLE;
        }
        if (upload != VK_NULL_HANDLE) {
            fn.vkDestroyBuffer(handle, upload, nullptr);
            upload = VK_NULL_HANDLE;
        }
        fn.vkFreeMemory(handle, image_memory, nullptr);
        fn.vkDestroyImage(handle, image, nullptr);
    };
    if (fn.vkCreateBuffer(handle, &buffer_info, nullptr, &upload) != VK_SUCCESS) {
        release();
        if (error) *error = "vkCreateBuffer failed for the Aperture sprite upload";
        return false;
    }
    VkMemoryRequirements buffer_requirements{};
    fn.vkGetBufferMemoryRequirements(handle, upload, &buffer_requirements);
    uint32_t buffer_type = device->FindMemoryType(
        buffer_requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (buffer_type == UINT32_MAX) {
        buffer_type = device->FindMemoryType(
            buffer_requirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    }
    if (buffer_type == UINT32_MAX) {
        release();
        if (error) *error = "no host-visible memory for the Aperture sprite upload";
        return false;
    }
    bool coherent = false;
    VkPhysicalDeviceMemoryProperties2 memory_properties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    const auto get_memory_properties =
        instance->loader().functions().vkGetPhysicalDeviceMemoryProperties2;
    if (get_memory_properties != nullptr) {
        get_memory_properties(selected->physical_device, &memory_properties);
        coherent =
            (memory_properties.memoryProperties.memoryTypes[buffer_type]
                 .propertyFlags &
             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
    }
    VkMemoryAllocateInfo buffer_allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    buffer_allocate.allocationSize = buffer_requirements.size;
    buffer_allocate.memoryTypeIndex = buffer_type;
    if (fn.vkAllocateMemory(handle, &buffer_allocate, nullptr, &upload_memory) !=
        VK_SUCCESS) {
        release();
        if (error) *error = "vkAllocateMemory failed for the Aperture sprite upload";
        return false;
    }
    if (fn.vkBindBufferMemory(handle, upload, upload_memory, 0) != VK_SUCCESS ||
        fn.vkMapMemory(handle, upload_memory, 0, pixel_bytes, 0, &mapped) !=
            VK_SUCCESS ||
        mapped == nullptr) {
        release();
        if (error) *error = "Aperture sprite upload buffer map failed";
        return false;
    }
    std::memcpy(mapped, replay.rendered_pixels.data(),
                static_cast<size_t>(pixel_bytes));
    if (!coherent) {
        const auto flush = reinterpret_cast<PFN_vkFlushMappedMemoryRanges>(
            fn.vkGetDeviceProcAddr(handle, "vkFlushMappedMemoryRanges"));
        if (flush == nullptr) {
            fn.vkUnmapMemory(handle, upload_memory);
            release();
            if (error) *error =
                "vkFlushMappedMemoryRanges is unavailable for the sprite upload";
            return false;
        }
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory = upload_memory;
        range.offset = 0;
        range.size = VK_WHOLE_SIZE;
        if (flush(handle, 1, &range) != VK_SUCCESS) {
            fn.vkUnmapMemory(handle, upload_memory);
            release();
            if (error) *error =
                "vkFlushMappedMemoryRanges failed for the sprite upload";
            return false;
        }
    }
    fn.vkUnmapMemory(handle, upload_memory);

    VkCommandBuffer command = device->AllocateCommandBuffer(error);
    VkFence fence = command ? device->CreateFence(false, error) : VK_NULL_HANDLE;
    if (command == VK_NULL_HANDLE || fence == VK_NULL_HANDLE) {
        if (command != VK_NULL_HANDLE) device->FreeCommandBuffer(command);
        if (fence != VK_NULL_HANDLE) fn.vkDestroyFence(handle, fence, nullptr);
        release();
        if (error && error->empty()) *error = "Aperture sprite command/fence creation failed";
        return false;
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(command, &begin);
    const VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier to_destination{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_destination.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_destination.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_destination.image = image;
    to_destination.subresourceRange = color_range;
    to_destination.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_destination.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_destination.srcAccessMask = 0;
    to_destination.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                            1, &to_destination);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {width, height, 1};
    fn.vkCmdCopyBufferToImage(command, upload, image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    VkImageMemoryBarrier to_general{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_general.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_general.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_general.image = image;
    to_general.subresourceRange = color_range;
    to_general.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_general.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    to_general.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_general.dstAccessMask = 0;
    fn.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &to_general);
    fn.vkEndCommandBuffer(command);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    const VkResult submit_result = fn.vkQueueSubmit(device->queue(), 1, &submit, fence);
    const VkResult wait_result =
        submit_result == VK_SUCCESS
            ? fn.vkWaitForFences(handle, 1, &fence, VK_TRUE, UINT64_MAX)
            : submit_result;
    if (submit_result != VK_SUCCESS || wait_result != VK_SUCCESS) {
        fn.vkDeviceWaitIdle(handle);
        device->FreeCommandBuffer(command);
        fn.vkDestroyFence(handle, fence, nullptr);
        release();
        if (error) *error = "Aperture sprite upload submit failed";
        return false;
    }
    device->FreeCommandBuffer(command);
    fn.vkDestroyFence(handle, fence, nullptr);
    release();
    *checksum = ComputeGpuChecksum(replay.rendered_pixels.data(),
                                   replay.rendered_pixels.size());
    if (validation_requested &&
        (!instance->validation_enabled() ||
         !instance->debug_messenger_active() ||
         instance->validation_error_count() != 0)) {
        if (error) {
            *error = !instance->validation_enabled()
                         ? "Vulkan validation was requested but not enabled"
                         : (!instance->debug_messenger_active()
                                ? "Vulkan validation messenger is not active"
                                : "Vulkan validation reported errors in the Aperture sprite upload");
        }
        return false;
    }
    return true;
}

json::Value CapturedDrawReplayToJson(const CapturedDrawReplayResult& result,
                                     const std::string& build, const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_game_draw_replay");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("error_detail", result.error_detail);
    root.Set("capture_dir", result.capture_dir);
    root.Set("draw_index", result.draw_index);
    root.Set("draw_type", result.draw_type);
    root.Set("index_count", result.index_count);
    root.Set("start_index", result.start_index);
    root.Set("base_vertex", result.base_vertex);
    root.Set("indirect", result.indirect);
    root.Set("indirect_bytes", result.indirect_bytes);
    root.Set("vertex_count", result.vertex_count);
    root.Set("start_vertex", result.start_vertex);
    root.Set("instance_count", result.instance_count);
    root.Set("start_instance", result.start_instance);
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("rtv_samples", result.rtv_samples);
    root.Set("format", result.format);
    root.Set("vs_dxbc_hash", result.vs_dxbc_hash);
    root.Set("ps_dxbc_hash", result.ps_dxbc_hash);
    root.Set("vs_spirv_hash", result.vs_spirv_hash);
    root.Set("ps_spirv_hash", result.ps_spirv_hash);
    root.Set("translator", result.translator);
    root.Set("backend_name", result.backend_name);
    root.Set("backend_path", result.backend_path);
    root.Set("backend_arguments", result.backend_arguments);
    root.Set("shader_dir", result.shader_dir);
    root.Set("vulkan_gpu", result.vulkan_gpu);
    root.Set("validation_requested", result.validation_requested);
    root.Set("validation_enabled", result.validation_enabled);
    root.Set("validation_clean", result.validation_clean);
    root.Set("validation_error_count", result.validation_error_count);
    root.Set("mismatched_before_samples", result.mismatched_before_samples);
    root.Set("float_comparison_ran", result.float_comparison_ran);
    root.Set("float_max_relative_error", result.float_max_relative_error);
    root.Set("float_rgb_max_relative_error", result.float_rgb_max_relative_error);
    root.Set("float_alpha_max_relative_error", result.float_alpha_max_relative_error);
    root.Set("float_tolerance_match", result.float_tolerance_match);
    root.Set("mismatch_box_valid", result.mismatch_box_valid);
    root.Set("mismatch_min_x", result.mismatch_min_x);
    root.Set("mismatch_min_y", result.mismatch_min_y);
    root.Set("mismatch_max_x", result.mismatch_max_x);
    root.Set("mismatch_max_y", result.mismatch_max_y);
    root.Set("validation_note", result.validation_note);
    root.Set("denorm_flush_fallback", result.denorm_fallback);
    root.Set("pipeline_created", result.pipeline_created);
    root.Set("render_ok", result.render_ok);
    root.Set("reference_available", result.reference_available);
    root.Set("comparison_ran", result.comparison_ran);
    root.Set("pixels_match", result.pixels_match);
    root.Set("rtv_changed", result.rtv_changed);
    root.Set("max_delta", result.max_delta);
    root.Set("mismatched_pixels", result.mismatched_pixels);
    root.Set("edge_tolerance", result.edge_tolerance);
    root.Set("edge_tolerance_accepted", result.edge_tolerance_accepted);
    root.Set("interpolation_tolerance", result.interpolation_tolerance);
    root.Set("interpolation_tolerance", result.interpolation_tolerance);
    root.Set("tolerated_pixels", result.tolerated_pixels);
    root.Set("reference_checksum", json::HexU64(result.reference_checksum));
    root.Set("rendered_checksum", json::HexU64(result.rendered_checksum));
    root.Set("depth_compare_ran", result.depth_compare_ran);
    root.Set("depth_match", result.depth_match);
    root.Set("depth_mismatched_samples", result.depth_mismatched_samples);
    root.Set("depth_max_delta", static_cast<double>(result.depth_max_delta));
    root.Set("depth_reference_checksum",
             json::HexU64(result.depth_reference_checksum));
    root.Set("depth_rendered_checksum",
             json::HexU64(result.depth_rendered_checksum));
    root.Set("stencil_compare_ran", result.stencil_compare_ran);
    root.Set("stencil_compare_match", result.stencil_match);
    root.Set("stencil_mismatched_samples", result.stencil_mismatched_samples);
    root.Set("stencil_reference_depth_checksum",
             json::HexU64(result.stencil_reference_checksum));
    root.Set("stencil_rendered_depth_checksum",
             json::HexU64(result.stencil_rendered_checksum));
    root.Set("control", result.control);
    root.Set("control_detected", result.control_detected);
    root.Set("negative_control_detected", result.negative_control_detected);
    root.Set("perturb_texture", result.perturb_texture);
    root.Set("perturbation_detected", result.perturbation_detected);
    root.Set("perturb_ubo", result.perturb_ubo);
    root.Set("ubo_perturbation_detected", result.ubo_perturbation_detected);
    root.Set("stencil_seeded", result.stencil_seeded);
    root.Set("stencil_capture_changed", result.stencil_capture_changed);
    root.Set("seeded_match", result.seeded_match);
    root.Set("seeded_control_match", result.seeded_control_match);
    root.Set("seeded_max_delta", result.seeded_max_delta);
    root.Set("seeded_mismatched_pixels", result.seeded_mismatched_pixels);
    root.Set("seeded_reference_checksum", json::HexU64(result.seeded_reference_checksum));
    root.Set("seeded_rendered_checksum", json::HexU64(result.seeded_rendered_checksum));
    root.Set("stencil_read_mask", result.stencil_read_mask);
    root.Set("stencil_write_mask", result.stencil_write_mask);
    root.Set("stencil_reference", result.stencil_reference);
    root.Set("stencil_read_only", result.stencil_read_only);
    root.Set("stencil_sample_mask", result.stencil_sample_mask);
    root.Set("stencil_front_func", result.stencil_front_func);
    root.Set("stencil_front_pass", result.stencil_front_pass);
    root.Set("stencil_front_fail", result.stencil_front_fail);
    root.Set("stencil_front_zfail", result.stencil_front_zfail);
    root.Set("stencil_back_func", result.stencil_back_func);
    root.Set("stencil_back_pass", result.stencil_back_pass);
    root.Set("stencil_back_fail", result.stencil_back_fail);
    root.Set("stencil_back_zfail", result.stencil_back_zfail);
    root.Set("stencil_topology", result.stencil_topology);
    root.Set("stencil_scissor", result.stencil_scissor);
    root.Set("viewport_x", result.viewport_x);
    root.Set("viewport_y", result.viewport_y);
    root.Set("viewport_width", result.viewport_width);
    root.Set("viewport_height", result.viewport_height);
    root.Set("mrt_rtv0_changed", result.mrt_rtv0_changed);
    root.Set("mrt_rtv1_changed", result.mrt_rtv1_changed);
    root.Set("mrt_match0", result.mrt_match0);
    root.Set("mrt_match1", result.mrt_match1);
    root.Set("mrt_mismatched0", result.mrt_mismatched0);
    root.Set("mrt_mismatched1", result.mrt_mismatched1);
    root.Set("mrt_max_delta0", result.mrt_max_delta0);
    root.Set("mrt_max_delta1", result.mrt_max_delta1);
    root.Set("mrt_reference0", json::HexU64(result.mrt_reference0));
    root.Set("mrt_rendered0", json::HexU64(result.mrt_rendered0));
    root.Set("mrt_reference1", json::HexU64(result.mrt_reference1));
    root.Set("mrt_rendered1", json::HexU64(result.mrt_rendered1));
    root.Set("mrt_slot_count", result.mrt_slot_count);
    if (!result.mrt_slot_match.empty()) {
        json::Value::Array slots;
        for (size_t i = 0; i < result.mrt_slot_match.size(); ++i) {
            json::Value slot;
            slot.MakeObject();
            slot.Set("index", static_cast<uint32_t>(i));
            slot.Set("changed",
                     i < result.mrt_slot_changed.size() &&
                         result.mrt_slot_changed[i]);
            slot.Set("match", result.mrt_slot_match[i]);
            slot.Set("mismatched_pixels",
                     i < result.mrt_slot_mismatched.size()
                         ? result.mrt_slot_mismatched[i]
                         : 0u);
            slot.Set("max_delta",
                     i < result.mrt_slot_max_delta.size()
                         ? result.mrt_slot_max_delta[i]
                         : 0u);
            slot.Set("reference",
                     json::HexU64(i < result.mrt_slot_reference.size()
                                      ? result.mrt_slot_reference[i]
                                      : 0u));
            slot.Set("rendered",
                     json::HexU64(i < result.mrt_slot_rendered.size()
                                      ? result.mrt_slot_rendered[i]
                                      : 0u));
            slots.push_back(slot);
        }
        root.Set("mrt_slots", json::Value(slots));
    }
    root.Set("note", result.note);
    return root;
}

CapturedDrawGateResult CheckCapturedDrawReplayGate(const CapturedDrawReplayResult& result) {
    CapturedDrawGateResult gate;
    if (result.outcome == "unsupported-capture" ||
        result.outcome == "unsupported-shaders") {
        gate.reason = result.error.empty() ? result.outcome : result.error;
        return gate;
    }
    if (result.outcome == "setup-failed" && !result.error.empty()) {
        gate.reason = result.error;
        return gate;
    }
    if (!result.validation_requested) {
        gate.reason = "validation was not requested";
        return gate;
    }
    if (!result.validation_enabled) {
        gate.reason = "validation layer is not enabled";
        return gate;
    }
    if (result.validation_error_count != 0) {
        gate.reason = "Vulkan validation errors: " +
                      std::to_string(result.validation_error_count);
        return gate;
    }
    if (!result.pipeline_created) {
        gate.reason = "pipeline was not created";
        return gate;
    }
    if (!result.render_ok) {
        gate.reason = "replay did not render";
        return gate;
    }
    if (!result.comparison_ran) {
        gate.reason = "RTV comparison did not run";
        return gate;
    }
    if (!result.rtv_changed) {
        gate.reason = "RTV before and after are identical; the draw did not change the target";
        return gate;
    }
    if (result.control) {
        gate.reason = "control replay is not a passing gate";
        return gate;
    }
    if (!result.pixels_match) {
        gate.reason = "RTV mismatch: " + std::to_string(result.mismatched_pixels) +
                      " pixels, max delta " + std::to_string(result.max_delta);
        return gate;
    }
    gate.passed = true;
    gate.reason = "exact RTV match with zero validation errors";
    return gate;
}

CapturedDrawGateResult CheckCapturedStencilReplayGate(
    const CapturedDrawReplayResult& result) {
    CapturedDrawGateResult gate;
    if (result.outcome == "unsupported-capture" ||
        result.outcome == "unsupported-shaders") {
        gate.reason = result.error.empty() ? result.outcome : result.error;
        return gate;
    }
    if (result.outcome == "setup-failed" && !result.error.empty()) {
        gate.reason = result.error;
        return gate;
    }
    if (!result.validation_requested) {
        gate.reason = "validation was not requested";
        return gate;
    }
    if (!result.validation_enabled) {
        gate.reason = "validation layer is not enabled";
        return gate;
    }
    if (result.validation_error_count != 0) {
        gate.reason = "Vulkan validation errors: " +
                      std::to_string(result.validation_error_count);
        return gate;
    }
    if (!result.pipeline_created) {
        gate.reason = "pipeline was not created";
        return gate;
    }
    if (!result.render_ok) {
        gate.reason = "replay did not render";
        return gate;
    }
    if (!result.comparison_ran) {
        gate.reason = "stencil comparison did not run";
        return gate;
    }
    if (result.control) {
        gate.reason = "control replay is not a passing gate";
        return gate;
    }
    if (result.stencil_seeded) {
        if (!result.pixels_match) {
            gate.reason = "captured stencil mismatch: " +
                          std::to_string(result.mismatched_pixels) +
                          " bytes, max delta " + std::to_string(result.max_delta);
            return gate;
        }
        if (!result.seeded_match) {
            gate.reason = "seeded stencil mismatch: " +
                          std::to_string(result.seeded_mismatched_pixels) +
                          " bytes, max delta " +
                          std::to_string(result.seeded_max_delta);
            return gate;
        }
        if (!result.seeded_control_match) {
            gate.reason =
                "seeded NEVER control did not preserve the stencil bands";
            return gate;
        }
        gate.passed = true;
        gate.reason = "seeded stencil state match with zero validation errors";
        return gate;
    }
    if (!result.stencil_capture_changed) {
        gate.reason =
            "captured stencil before and after are identical; the draw did not "
            "change the stencil buffer";
        return gate;
    }
    if (!result.pixels_match) {
        gate.reason = "stencil mismatch: " +
                      std::to_string(result.mismatched_pixels) + " bytes, max delta " +
                      std::to_string(result.max_delta);
        return gate;
    }
    gate.passed = true;
    gate.reason = "exact stencil match with zero validation errors";
    return gate;
}

CapturedDrawGateResult CheckCapturedMrtReplayGate(
    const CapturedDrawReplayResult& result) {
    CapturedDrawGateResult gate;
    if (result.outcome == "unsupported-capture" ||
        result.outcome == "unsupported-shaders") {
        gate.reason = result.error.empty() ? result.outcome : result.error;
        return gate;
    }
    if (result.outcome == "setup-failed" && !result.error.empty()) {
        gate.reason = result.error;
        return gate;
    }
    if (!result.validation_requested) {
        gate.reason = "validation was not requested";
        return gate;
    }
    if (!result.validation_enabled) {
        gate.reason = "validation layer is not enabled";
        return gate;
    }
    if (result.validation_error_count != 0) {
        gate.reason = "Vulkan validation errors: " +
                      std::to_string(result.validation_error_count);
        return gate;
    }
    if (!result.pipeline_created) {
        gate.reason = "pipeline was not created";
        return gate;
    }
    if (!result.render_ok) {
        gate.reason = "replay did not render";
        return gate;
    }
    if (!result.comparison_ran) {
        gate.reason = "MRT comparison did not run";
        return gate;
    }
    if (result.control) {
        gate.reason = "control replay is not a passing gate";
        return gate;
    }
    if (result.mrt_slot_count > 0 &&
        (result.mrt_slot_changed.size() != result.mrt_slot_count ||
         result.mrt_slot_match.size() != result.mrt_slot_count ||
         result.mrt_slot_mismatched.size() != result.mrt_slot_count ||
         result.mrt_slot_max_delta.size() != result.mrt_slot_count)) {
        gate.reason = "incomplete MRT slot results";
        return gate;
    }
    const bool all_changed =
        result.mrt_slot_count > 0
            ? std::all_of(result.mrt_slot_changed.begin(),
                          result.mrt_slot_changed.end(),
                          [](bool changed) { return changed; })
            : (result.mrt_rtv0_changed && result.mrt_rtv1_changed);
    if (!all_changed) {
        gate.reason = "one or more MRT targets did not change";
        return gate;
    }
    if (!result.mrt_slot_match.empty()) {
        for (size_t i = 0; i < result.mrt_slot_match.size(); ++i) {
            if (result.mrt_slot_match[i]) continue;
            gate.reason = "MRT mismatch: target" + std::to_string(i) + " " +
                          std::to_string(result.mrt_slot_mismatched[i]) +
                          " bytes/max " +
                          std::to_string(result.mrt_slot_max_delta[i]);
            return gate;
        }
    } else if (!result.mrt_match0 || !result.mrt_match1) {
        gate.reason = "MRT mismatch: target0 " +
                      std::to_string(result.mrt_mismatched0) + " bytes/max " +
                      std::to_string(result.mrt_max_delta0) + ", target1 " +
                      std::to_string(result.mrt_mismatched1) + " bytes/max " +
                      std::to_string(result.mrt_max_delta1);
        return gate;
    }
    gate.passed = true;
    gate.reason = result.mrt_slot_count > 0
                      ? std::to_string(result.mrt_slot_count) +
                            " MRT targets exact with zero validation errors"
                      : "both MRT targets exact with zero validation errors";
    return gate;
}

} // namespace vultra::translate
