// Vultra D3D12 translation helper (first increment).
//
// The d3d12.dll proxy cannot link vultra_core (it would import d3d12.lib, i.e.
// itself), so the Vulkan side lives here and the proxy loads this DLL at
// runtime. This increment creates the Vulkan device matching the D3D12
// adapter LUID and mirrors a committed resource as a Vulkan buffer (or a
// RGBA8 image), then releases it - proving the translation boundary.

#include "vultra/gpu/gpu_info.hpp"
#include "vultra/present/presenter.hpp"
#include "vultra/translate/dxbc_spirv.hpp"
#include "vultra/translate/glsl_spirv.hpp"
#include "vultra/vulkan/device.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace vk = vultra::vk;

namespace {

void LogLine(const std::string& line) {
    wchar_t path[MAX_PATH] = {};
    DWORD length = GetEnvironmentVariableW(L"VULTRA_D3D12_LOG", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        length = GetTempPathW(MAX_PATH, path);
        if (length == 0 || length + 16 >= MAX_PATH) return;
        wcscat_s(path, L"vultra-d3d12.log");
    }
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written,
              nullptr);
    CloseHandle(file);
}

// Logs the faulting address and a stack walk when the process crashes.
LONG CALLBACK CrashHandler(EXCEPTION_POINTERS* info) {
    if (info == nullptr || info->ExceptionRecord == nullptr) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    void* frames[32] = {};
    const USHORT count = RtlCaptureStackBackTrace(0, 32, frames, nullptr);
    std::string text = "crash code=0x";
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), "%08X",
                  static_cast<unsigned>(info->ExceptionRecord->ExceptionCode));
    text += buffer;
    text += " address=";
    std::snprintf(buffer, sizeof(buffer), "%p",
                  info->ExceptionRecord->ExceptionAddress);
    text += buffer;
    LogLine(text);
    for (USHORT i = 0; i < count; ++i) {
        MEMORY_BASIC_INFORMATION region{};
        wchar_t module_path[MAX_PATH] = {};
        const auto address = reinterpret_cast<uintptr_t>(frames[i]);
        std::string frame = "frame " + std::to_string(i) + " ";
        if (VirtualQuery(frames[i], &region, sizeof(region)) != 0 &&
            region.AllocationBase != nullptr &&
            GetModuleFileNameW(
                static_cast<HMODULE>(region.AllocationBase),
                module_path, MAX_PATH) != 0) {
            const auto base =
                reinterpret_cast<uintptr_t>(region.AllocationBase);
            std::wstring name(module_path);
            const size_t slash = name.find_last_of(L"\\");
            if (slash != std::wstring::npos) name = name.substr(slash + 1);
            std::string narrow(name.begin(), name.end());
            std::snprintf(buffer, sizeof(buffer), "%s+0x%llX", narrow.c_str(),
                          static_cast<unsigned long long>(address - base));
            frame += buffer;
        } else {
            std::snprintf(buffer, sizeof(buffer), "%p", frames[i]);
            frame += buffer;
        }
        LogLine(frame);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

struct MirrorState {
    vk::Loader loader;
    std::unique_ptr<vk::Instance> instance;
    std::unique_ptr<vk::Device> device;
    vultra::gpu::GpuInfo gpu;
    uint64_t luid = 0;
    bool initialized = false;
    std::mutex mutex;

    ~MirrorState() {
        // During process teardown the Vulkan loader may already be unloaded;
        // calling into it from static destructors crashes (stack: our DLL
        // calling a null function pointer from ntdll's init routine). Leak the
        // handles deliberately - the OS reclaims them.
        device.release();
        instance.release();
    }
};

// The last translated image, kept for the mirrored Present.
std::vector<uint32_t> g_last_pixels;
uint32_t g_last_width = 0;
uint32_t g_last_height = 0;

MirrorState g_states[2];
unsigned g_current_state = 0;
MirrorState& State() { return g_states[g_current_state]; }

struct Mirror {
    bool is_buffer = false;
    vk::BufferAllocation buffer;
    vk::ImageAllocation image;
    uint32_t width = 0;
    uint32_t height = 0;
};

std::map<unsigned long long, Mirror> g_mirrors;
std::vector<unsigned char> g_vs_spirv;
std::vector<unsigned char> g_ps_spirv;
std::vector<unsigned char> g_vertex_data;
unsigned g_vertex_stride = 0;
std::vector<unsigned char> g_constant_buffer;
std::vector<unsigned char> g_texture_data;
uint32_t g_texture_width = 0;
uint32_t g_texture_height = 0;
bool g_has_uav = false;
uint32_t g_uav_width = 0;
uint32_t g_uav_height = 0;
float g_clear_color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
unsigned long long g_next_mirror = 1;

void CleanupMirror() {
    std::lock_guard<std::mutex> lock(State().mutex);
    State().device.reset();
    State().instance.reset();
    State().initialized = false;
}

bool EnsureDevice(uint64_t luid, std::string* error) {
    if (State().initialized && State().luid == luid && State().device) return true;
    if (!State().loader.Initialize(error)) return false;
    wchar_t validation_text[8] = {};
    const bool validation =
        GetEnvironmentVariableW(L"VULTRA_D3D12_VALIDATION", validation_text, 8) == 1 &&
        validation_text[0] == L'1';
    vk::Instance::Options options;
    options.enable_surface = true;
    options.enable_validation = validation;
    options.enable_debug_messages = validation;
    State().instance = vk::Instance::Create(State().loader, options, error);
    if (!State().instance) return false;
    const auto gpus = State().instance->EnumerateGpus(error);
    const vultra::gpu::GpuInfo* selected = nullptr;
    // Multi-GPU: run the Vulkan side on another GPU than the D3D12 device.
    wchar_t gpu_text[8] = {};
    if (GetEnvironmentVariableW(L"VULTRA_D12_VULKAN_GPU", gpu_text, 8) > 0) {
        const unsigned index =
            static_cast<unsigned>(wcstoul(gpu_text, nullptr, 10));
        unsigned usable = 0;
        for (const auto& gpu : gpus) {
            if (!gpu.usable_for_benchmark()) continue;
            if (usable == index) {
                selected = &gpu;
                break;
            }
            ++usable;
        }
    }
    if (selected == nullptr) {
        for (const auto& gpu : gpus) {
            if (gpu.has_device_luid && gpu.device_luid == luid) {
                selected = &gpu;
                break;
            }
        }
    }
    if (selected == nullptr) {
        if (error) *error = "no Vulkan GPU matches the D3D12 adapter LUID";
        return false;
    }
    State().device = vk::Device::Create(State().loader, *selected, validation,
                                       error);
    if (!State().device) return false;
    State().gpu = *selected;
    State().luid = luid;
    State().initialized = true;
    static bool handler_installed = false;
    if (!handler_installed) {
        AddVectoredExceptionHandler(1, CrashHandler);
        handler_installed = true;
    }
    return true;
}

} // namespace

// Mirrors the intercepted D3D12 Present as a Vulkan present of the last
// translated image (the presenter validates the upload exactly).
extern "C" __declspec(dllexport) int vultra_d3d12_present(char* error,
                                                         size_t error_size) {
    std::lock_guard<std::mutex> lock(State().mutex);
    if (g_last_pixels.empty() || State().instance == nullptr) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "no translated image to present");
        }
        return -1;
    }
    vultra::present::PresentOptions options;
    options.width = g_last_width;
    options.height = g_last_height;
    options.pixels = &g_last_pixels;
    options.enable_validation = true;
    options.window_title = L"Vultra D3D12 present";
    const auto result = vultra::present::PresentFrame(
        State().loader, *State().instance, State().gpu, options);
    if (error != nullptr && error_size > 0) {
        std::snprintf(error, error_size,
                      "presented=%d validated=%d %s extent=%ux%u window=%ux%u "
                      "upload=0x%llX readback=0x%llX %s",
                      result.presented ? 1 : 0, result.validated ? 1 : 0,
                      result.format.c_str(), result.width, result.height,
                      result.window_width, result.window_height,
                      static_cast<unsigned long long>(result.upload_checksum),
                      static_cast<unsigned long long>(result.readback_checksum),
                      result.error.c_str());
    }
    return result.success && result.presented ? 0 : -1;
}

// Destroys the Vulkan objects. The proxy calls this when the D3D12 device
// wrapper is released - i.e. from the application's main thread, before any
// DLL unload begins.
extern "C" __declspec(dllexport) void vultra_d3d12_shutdown() {
    std::lock_guard<std::mutex> lock(State().mutex);
    State().device.reset();
    State().instance.reset();
    State().initialized = false;
}

// Mirrors a D3D12 resource and keeps it alive; returns its id (0 on failure).
extern "C" __declspec(dllexport) unsigned long long vultra_d3d12_mirror_resource(
    unsigned long long adapter_luid, unsigned dimension,
    unsigned long long width, unsigned height, unsigned depth_or_array,
    unsigned format, unsigned mips, char* error, size_t error_size) {
    std::lock_guard<std::mutex> lock(State().mutex);
    std::string message;
    if (!EnsureDevice(adapter_luid, &message)) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "%s", message.c_str());
        }
        return -1;
    }
    int status = 0;
    if (dimension == 1 /* D3D12_RESOURCE_DIMENSION_BUFFER */) {
        auto buffer = State().device->CreateBuffer(
            static_cast<size_t>(width),
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &message, false);
        if (!buffer.buffer) {
            status = -1;
        } else {
            std::snprintf(error != nullptr ? error : nullptr,
                          error != nullptr ? error_size : 0,
                          "Vulkan buffer mirrored (%llu bytes)",
                          static_cast<unsigned long long>(buffer.allocation_size));
            Mirror mirror;
            mirror.is_buffer = true;
            mirror.buffer = buffer;
            g_mirrors[g_next_mirror] = mirror;
            return g_next_mirror++;
        }
    } else if (dimension == 3 /* D3D12_RESOURCE_DIMENSION_TEXTURE2D */) {
        const VkFormat vk_format = format == 28 ? VK_FORMAT_R8G8B8A8_UNORM
                                  : format == 29 ? VK_FORMAT_R8G8B8A8_SRGB
                                                 : VK_FORMAT_UNDEFINED;
        if (vk_format == VK_FORMAT_UNDEFINED) {
            status = -1;
            message = "texture format is not mirrored yet";
        } else {
            auto image = State().device->CreateImage2D(
                static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                vk_format, VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_SAMPLED_BIT |
                               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT, &message, true, mips == 0 ? 1 : mips,
                depth_or_array == 0 ? 1 : depth_or_array);
            if (!image.image) {
                status = -1;
            } else {
                std::snprintf(error != nullptr ? error : nullptr,
                              error != nullptr ? error_size : 0,
                              "Vulkan image mirrored (%llux%u)",
                              static_cast<unsigned long long>(width), height);
                Mirror mirror;
                mirror.image = image;
                mirror.width = static_cast<uint32_t>(width);
                mirror.height = static_cast<uint32_t>(height);
                g_mirrors[g_next_mirror] = mirror;
                return g_next_mirror++;
            }
        }
    } else {
        status = -1;
        message = "resource dimension is not mirrored yet";
    }
    if (status != 0 && error != nullptr && error_size > 0) {
        std::snprintf(error, error_size, "%s", message.c_str());
    }
    return 0;
}

// Translates the D3D12 pipeline's VS/PS DXBC and keeps the SPIR-V for the next
// draw translation.
extern "C" __declspec(dllexport) int vultra_d3d12_set_pipeline(
    const void* vs_dxbc, size_t vs_size, const void* ps_dxbc, size_t ps_size,
    char* error, size_t error_size) {
    std::lock_guard<std::mutex> lock(State().mutex);
    const auto translate = [](const void* data, size_t size, const char* profile) {
        vultra::translate::DxbcSpirvRequest request;
        const auto* bytes = static_cast<const uint8_t*>(data);
        request.dxbc.assign(bytes, bytes + size);
        request.profile = profile;
        return vultra::translate::TranslateDxbcToSpirv(request);
    };
    const auto vs = translate(vs_dxbc, vs_size, "vs_5_0");
    if (!vs.success) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "VS translation failed: %s",
                          vs.error.c_str());
        }
        return -1;
    }
    const auto ps = translate(ps_dxbc, ps_size, "ps_5_0");
    if (!ps.success) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "PS translation failed: %s",
                          ps.error.c_str());
        }
        return -1;
    }
    // Canonicalize the backend's raw set-0 bindings to the Vultra layout
    // (VS set 0, PS set 1 with sampler/image/combined registers).
    g_vs_spirv = vs.spirv;
    g_ps_spirv = ps.spirv;
    vultra::translate::ExternalStageBindingCounts vs_counts;
    vultra::translate::ExternalStageBindingCounts ps_counts;
    bool changed = false;
    if (!vultra::translate::CanonicalizeExternalVertexBindings(
            &g_vs_spirv, &vs_counts, &changed) ||
        !vultra::translate::CanonicalizeExternalPixelBindings(
            &g_ps_spirv, &ps_counts, &changed)) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "binding canonicalization failed");
        }
        return -1;
    }
    // Keep the translated modules for offline inspection.
    if (FILE* vs_file = nullptr; _wfopen_s(&vs_file, L"vultra-d3d12-vs.spv", L"wb") == 0 && vs_file != nullptr) {
        std::fwrite(g_vs_spirv.data(), 1, g_vs_spirv.size(), vs_file);
        std::fclose(vs_file);
    }
    if (FILE* ps_file = nullptr; _wfopen_s(&ps_file, L"vultra-d3d12-ps.spv", L"wb") == 0 && ps_file != nullptr) {
        std::fwrite(g_ps_spirv.data(), 1, g_ps_spirv.size(), ps_file);
        std::fclose(ps_file);
    }
    if (error != nullptr && error_size > 0) {
        std::snprintf(error, error_size, "VS %u bytes, PS %u bytes",
                      static_cast<unsigned>(g_vs_spirv.size()),
                      static_cast<unsigned>(g_ps_spirv.size()));
    }
    return 0;
}

// Keeps the D3D12 vertex stream for the next translated draw.
extern "C" __declspec(dllexport) int vultra_d3d12_set_vertex_data(
    const void* data, size_t size, unsigned stride, char* error,
    size_t error_size) {
    std::lock_guard<std::mutex> lock(State().mutex);
    if (data == nullptr || size == 0 || stride == 0) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "invalid vertex data");
        }
        return -1;
    }
    const auto* bytes = static_cast<const unsigned char*>(data);
    g_vertex_data.assign(bytes, bytes + size);
    g_vertex_stride = stride;
    if (error != nullptr && error_size > 0) {
        std::snprintf(error, error_size, "kept %u bytes stride %u",
                      static_cast<unsigned>(size), stride);
    }
    return 0;
}

// Keeps the captured SRV texture contents for the next translated draw.
extern "C" __declspec(dllexport) int vultra_d3d12_set_texture(
    const void* data, size_t size, unsigned width, unsigned height,
    char* error, size_t error_size) {
    std::lock_guard<std::mutex> lock(State().mutex);
    if (data == nullptr || size == 0 || width == 0 || height == 0) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "invalid texture data");
        }
        return -1;
    }
    const auto* bytes = static_cast<const unsigned char*>(data);
    g_texture_data.assign(bytes, bytes + size);
    g_texture_width = width;
    g_texture_height = height;
    if (error != nullptr && error_size > 0) {
        std::snprintf(error, error_size, "kept %u bytes %ux%u",
                      static_cast<unsigned>(size), width, height);
    }
    return 0;
}

// Records the UAV the next translated draw binds as a storage image.
extern "C" __declspec(dllexport) void vultra_d3d12_set_uav(unsigned width,
                                                           unsigned height) {
    g_has_uav = width != 0 && height != 0;
    g_uav_width = width;
    g_uav_height = height;
}

// Keeps the captured render-target clear colour for the translated pass.
extern "C" __declspec(dllexport) void vultra_d3d12_set_clear_color(float red,
                                                                  float green,
                                                                  float blue,
                                                                  float alpha) {
    std::lock_guard<std::mutex> lock(State().mutex);
    g_clear_color[0] = red;
    g_clear_color[1] = green;
    g_clear_color[2] = blue;
    g_clear_color[3] = alpha;
}

// Keeps the root CBV contents for the next translated draw.
extern "C" __declspec(dllexport) int vultra_d3d12_set_constant_buffer(
    const void* data, size_t size, char* error, size_t error_size) {
    std::lock_guard<std::mutex> lock(State().mutex);
    if (data == nullptr || size == 0 || size > 4096) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "invalid constant buffer");
        }
        return -1;
    }
    const auto* bytes = static_cast<const unsigned char*>(data);
    g_constant_buffer.assign(bytes, bytes + size);
    if (error != nullptr && error_size > 0) {
        std::snprintf(error, error_size, "kept %u bytes", static_cast<unsigned>(size));
    }
    return 0;
}

// Renders a full-screen triangle into a mirrored image with a Vulkan graphics
// pipeline and returns the FNV-1a checksum of the readback (0 on failure).
extern "C" __declspec(dllexport) unsigned long long vultra_d3d12_draw_test(
    unsigned long long id, char* error, size_t error_size) {
    LogLine("draw: entered");
    std::lock_guard<std::mutex> lock(State().mutex);
    const auto found = g_mirrors.find(id);
    if (found == g_mirrors.end() || found->second.is_buffer ||
        State().device == nullptr) {
        return 0;
    }
    Mirror& mirror = found->second;
    const VkDevice device = State().device->handle();
    const auto& fn = State().device->fn();
    const auto fail = [error, error_size](const std::string& message) {
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size, "%s", message.c_str());
        }
        return 0ull;
    };
    const char* vs_source =
        "#version 450\n"
        "void main() {\n"
        "  vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);\n"
        "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
        "}\n";
    const char* ps_source =
        "#version 450\n"
        "layout(location = 0) out vec4 color;\n"
        "void main() { color = vec4(0.25, 0.5, 0.75, 1.0); }\n";
    vultra::translate::GlslSpirvRequest vs_request;
    vs_request.source = vs_source;
    vs_request.pixel_stage = false;
    const auto vs_result = vultra::translate::TranslateGlslToSpirv(vs_request);
    if (!vs_result.success) return fail("VS GLSL translation failed: " + vs_result.error);
    vultra::translate::GlslSpirvRequest ps_request;
    ps_request.source = ps_source;
    ps_request.pixel_stage = true;
    const auto ps_result = vultra::translate::TranslateGlslToSpirv(ps_request);
    if (!ps_result.success) return fail("PS GLSL translation failed: " + ps_result.error);

    // Prefer the translated D3D12 pipeline shaders when the layer captured
    // one; the GLSL pair is the fallback.
    const std::vector<unsigned char>& vs_bytes =
        g_vs_spirv.empty() ? vs_result.spirv : g_vs_spirv;
    const std::vector<unsigned char>& ps_bytes =
        g_ps_spirv.empty() ? ps_result.spirv : g_ps_spirv;
    std::string message;
    VkShaderModule vs = State().device->CreateShaderModule(
        vs_bytes.data(), vs_bytes.size(), &message);
    VkShaderModule ps = State().device->CreateShaderModule(
        ps_bytes.data(), ps_bytes.size(), &message);
    if (vs == VK_NULL_HANDLE || ps == VK_NULL_HANDLE) {
        return fail("shader module creation failed: " + message);
    }

    VkAttachmentDescription attachment{};
    attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference reference{0,
                                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    VkRenderPassCreateInfo pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    pass_info.attachmentCount = 1;
    pass_info.pAttachments = &attachment;
    pass_info.subpassCount = 1;
    pass_info.pSubpasses = &subpass;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    if (fn.vkCreateRenderPass(device, &pass_info, nullptr, &render_pass) != VK_SUCCESS) {
        return fail("vkCreateRenderPass failed");
    }
    VkFramebufferCreateInfo framebuffer_info{
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &mirror.image.view;
    framebuffer_info.width = mirror.width;
    framebuffer_info.height = mirror.height;
    framebuffer_info.layers = 1;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    if (fn.vkCreateFramebuffer(device, &framebuffer_info, nullptr, &framebuffer) !=
        VK_SUCCESS) {
        return fail("vkCreateFramebuffer failed");
    }
    const bool has_constants = !g_constant_buffer.empty();
    VkDescriptorSetLayoutBinding ubo_binding{};
    ubo_binding.binding = 0;
    ubo_binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    ubo_binding.descriptorCount = 1;
    ubo_binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    VkDescriptorSetLayoutCreateInfo set_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set_layout_info.bindingCount = has_constants ? 1u : 0u;
    set_layout_info.pBindings = has_constants ? &ubo_binding : nullptr;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    if (fn.vkCreateDescriptorSetLayout(device, &set_layout_info, nullptr,
                                      &set_layout) != VK_SUCCESS) {
        return fail("vkCreateDescriptorSetLayout failed");
    }
    const bool has_texture = !g_texture_data.empty();
    // The canonical PS set uses separate sampler (4 + reg) and sampled image
    // (12 + reg) bindings, plus the combined form (20 + reg).
    LogLine("draw: before set layout");
    VkDescriptorSetLayoutBinding sampler_bindings[4]{};
    sampler_bindings[0].binding = 4;  // s0
    sampler_bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    sampler_bindings[0].descriptorCount = 1;
    sampler_bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    sampler_bindings[1].binding = 12;  // t0
    sampler_bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    sampler_bindings[1].descriptorCount = 1;
    sampler_bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    sampler_bindings[2].binding = 20;  // combined t0/s0
    sampler_bindings[2].descriptorType =
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    sampler_bindings[2].descriptorCount = 1;
    sampler_bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    const bool has_uav = g_has_uav;
    sampler_bindings[3].binding = 29;
    sampler_bindings[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    sampler_bindings[3].descriptorCount = 1;
    sampler_bindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo sampler_layout_info{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sampler_layout_info.bindingCount =
        has_texture ? (has_uav ? 4u : 3u) : (has_uav ? 1u : 0u);
    sampler_layout_info.pBindings =
        has_texture ? sampler_bindings : &sampler_bindings[3];
    VkDescriptorSetLayout sampler_set_layout = VK_NULL_HANDLE;
    if (fn.vkCreateDescriptorSetLayout(device, &sampler_layout_info, nullptr,
                                      &sampler_set_layout) != VK_SUCCESS) {
        return fail("vkCreateDescriptorSetLayout (sampler) failed");
    }
    LogLine("draw: set layout done");
    const VkDescriptorSetLayout set_layouts[2] = {set_layout, sampler_set_layout};
    VkPipelineLayoutCreateInfo layout_info{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout_info.setLayoutCount = has_constants ? 2u : 1u;
    layout_info.pSetLayouts = has_constants ? set_layouts : &sampler_set_layout;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    if (fn.vkCreatePipelineLayout(device, &layout_info, nullptr, &pipeline_layout) !=
        VK_SUCCESS) {
        return fail("vkCreatePipelineLayout failed");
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
    VkVertexInputBindingDescription vertex_binding{0, g_vertex_stride,
                                                  VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription vertex_attributes[2]{};
    vertex_attributes[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
    vertex_attributes[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12};
    const bool has_vertices = !g_vertex_data.empty() && g_vertex_stride != 0;
    VkPipelineVertexInputStateCreateInfo vertex_input{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (has_vertices) {
        vertex_input.vertexBindingDescriptionCount = 1;
        vertex_input.pVertexBindingDescriptions = &vertex_binding;
        vertex_input.vertexAttributeDescriptionCount = 2;
        vertex_input.pVertexAttributeDescriptions = vertex_attributes;
    }
    VkPipelineInputAssemblyStateCreateInfo input_assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    // D3D NDC is y-up while Vulkan NDC is y-down: flip the viewport.
    VkViewport viewport{0.0f, static_cast<float>(mirror.height),
                        static_cast<float>(mirror.width),
                        -static_cast<float>(mirror.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {mirror.width, mirror.height}};
    VkPipelineViewportStateCreateInfo viewport_state{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = 1;
    viewport_state.pViewports = &viewport;
    viewport_state.scissorCount = 1;
    viewport_state.pScissors = &scissor;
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
    blend_attachment.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo blend{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;
    VkGraphicsPipelineCreateInfo pipeline_info{
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterizer;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pColorBlendState = &blend;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (fn.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_info,
                                    nullptr, &pipeline) != VK_SUCCESS) {
        return fail("vkCreateGraphicsPipelines failed");
    }
    auto readback = State().device->CreateBuffer(
        static_cast<size_t>(mirror.width) * mirror.height * 4,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        &message, true);
    if (!readback.buffer) return fail("readback buffer creation failed");
    // Uniform buffer and descriptor set for the root CBV.
    vk::BufferAllocation constant_buffer;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    if (has_constants) {
        constant_buffer = State().device->CreateBuffer(
            g_constant_buffer.size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &message, true);
        if (!constant_buffer.buffer) return fail("uniform buffer creation failed");
        std::memcpy(constant_buffer.mapped, g_constant_buffer.data(),
                    g_constant_buffer.size());
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
        VkDescriptorPoolCreateInfo pool_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool_info.maxSets = 1;
        pool_info.poolSizeCount = 1;
        pool_info.pPoolSizes = &pool_size;
        if (fn.vkCreateDescriptorPool(device, &pool_info, nullptr,
                                     &descriptor_pool) != VK_SUCCESS) {
            return fail("vkCreateDescriptorPool failed");
        }
        VkDescriptorSetAllocateInfo set_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        set_info.descriptorPool = descriptor_pool;
        set_info.descriptorSetCount = 1;
        set_info.pSetLayouts = &set_layout;
        if (fn.vkAllocateDescriptorSets(device, &set_info, &descriptor_set) !=
            VK_SUCCESS) {
            return fail("vkAllocateDescriptorSets failed");
        }
        VkDescriptorBufferInfo buffer_info{constant_buffer.buffer, 0,
                                           g_constant_buffer.size()};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = descriptor_set;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &buffer_info;
        fn.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }
    // Texture upload and combined image sampler.
    vk::BufferAllocation texture_staging;
    vk::ImageAllocation texture_image;
    VkSampler texture_sampler = VK_NULL_HANDLE;
    VkDescriptorPool sampler_pool = VK_NULL_HANDLE;
    VkDescriptorSet sampler_set = VK_NULL_HANDLE;
    vk::ImageAllocation uav_image;
    if (has_texture || has_uav) {
        texture_image = State().device->CreateImage2D(
            g_texture_width, g_texture_height, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, &message, true);
        if (!texture_image.image) return fail("texture image creation failed");
        texture_staging = State().device->CreateBuffer(
            g_texture_data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &message, true);
        if (!texture_staging.buffer) return fail("texture staging creation failed");
        std::memcpy(texture_staging.mapped, g_texture_data.data(),
                    g_texture_data.size());
        VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler_info.magFilter = VK_FILTER_NEAREST;
        sampler_info.minFilter = VK_FILTER_NEAREST;
        sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_info.maxLod = VK_LOD_CLAMP_NONE;
        if (fn.vkCreateSampler(device, &sampler_info, nullptr, &texture_sampler) !=
            VK_SUCCESS) {
            return fail("vkCreateSampler failed");
        }
        VkDescriptorPoolSize pool_sizes[4] = {
            {VK_DESCRIPTOR_TYPE_SAMPLER, 1},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
        VkDescriptorPoolCreateInfo pool_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool_info.maxSets = 1;
        pool_info.poolSizeCount = has_uav ? 4u : 3u;
        pool_info.pPoolSizes = pool_sizes;
        if (fn.vkCreateDescriptorPool(device, &pool_info, nullptr,
                                     &sampler_pool) != VK_SUCCESS) {
            return fail("vkCreateDescriptorPool (sampler) failed");
        }
        VkDescriptorSetAllocateInfo sampler_set_info{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        sampler_set_info.descriptorPool = sampler_pool;
        sampler_set_info.descriptorSetCount = 1;
        sampler_set_info.pSetLayouts = &sampler_set_layout;
        if (fn.vkAllocateDescriptorSets(device, &sampler_set_info, &sampler_set) !=
            VK_SUCCESS) {
            return fail("vkAllocateDescriptorSets (sampler) failed");
        }
        LogLine("draw: descriptor set allocated");
        if (has_uav) {
            LogLine("uav: create image start");
            uav_image = State().device->CreateImage2D(
                g_uav_width, g_uav_height, VK_FORMAT_R8G8B8A8_UNORM,
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT, &message, true);
            if (!uav_image.image) return fail("UAV image creation failed");
            LogLine("uav: create image done");
        }
    }
    VkCommandBuffer command_buffer = State().device->AllocateCommandBuffer(&message);
    if (command_buffer == VK_NULL_HANDLE) return fail("command buffer allocation failed");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    fn.vkBeginCommandBuffer(command_buffer, &begin);
                VkImageMemoryBarrier uav_barrier{
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                uav_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                uav_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                uav_barrier.image = uav_image.image;
                uav_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                uav_barrier.subresourceRange.levelCount = 1;
                uav_barrier.subresourceRange.layerCount = 1;
                uav_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                uav_barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
                uav_barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                fn.vkCmdPipelineBarrier(command_buffer,
                                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                                        nullptr, 0, nullptr, 1, &uav_barrier);
    VkClearValue clear{};
    clear.color = {{g_clear_color[0], g_clear_color[1], g_clear_color[2],
                    g_clear_color[3]}};
    VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    render_begin.renderPass = render_pass;
    render_begin.framebuffer = framebuffer;
    render_begin.renderArea.extent = {mirror.width, mirror.height};
    render_begin.clearValueCount = 1;
    render_begin.pClearValues = &clear;
    fn.vkCmdBeginRenderPass(command_buffer, &render_begin,
                            VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          pipeline);
    if (has_texture) {
        VkImageMemoryBarrier upload_barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        upload_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        upload_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        upload_barrier.image = texture_image.image;
        upload_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        upload_barrier.subresourceRange.levelCount = 1;
        upload_barrier.subresourceRange.layerCount = 1;
        upload_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        upload_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        upload_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                nullptr, 1, &upload_barrier);
        VkBufferImageCopy texture_copy{};
        texture_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        texture_copy.imageSubresource.layerCount = 1;
        texture_copy.imageExtent = {g_texture_width, g_texture_height, 1};
        fn.vkCmdCopyBufferToImage(command_buffer, texture_staging.buffer,
                                  texture_image.image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &texture_copy);
        upload_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        upload_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        upload_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        upload_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                                nullptr, 0, nullptr, 1, &upload_barrier);
        VkDescriptorImageInfo sampler_image{};
        sampler_image.sampler = texture_sampler;
        sampler_image.imageView = texture_image.view;
        sampler_image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet sampler_writes[4]{};
        sampler_writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sampler_writes[0].dstSet = sampler_set;
        sampler_writes[0].dstBinding = 4;
        sampler_writes[0].descriptorCount = 1;
        sampler_writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        sampler_writes[0].pImageInfo = &sampler_image;
        sampler_writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sampler_writes[1].dstSet = sampler_set;
        sampler_writes[1].dstBinding = 12;
        sampler_writes[1].descriptorCount = 1;
        sampler_writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        sampler_writes[1].pImageInfo = &sampler_image;
        sampler_writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sampler_writes[2].dstSet = sampler_set;
        sampler_writes[2].dstBinding = 20;
        sampler_writes[2].descriptorCount = 1;
        sampler_writes[2].descriptorType =
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sampler_writes[2].pImageInfo = &sampler_image;
        if (has_uav) {
            VkDescriptorImageInfo uav_info{};
            uav_info.imageView = uav_image.view;
            uav_info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            sampler_writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            sampler_writes[3].dstSet = sampler_set;
            sampler_writes[3].dstBinding = 29;
            sampler_writes[3].descriptorCount = 1;
            sampler_writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            sampler_writes[3].pImageInfo = &uav_info;
        }
        LogLine("draw: before descriptor update");
        fn.vkUpdateDescriptorSets(device, has_uav ? 4 : 3, sampler_writes, 0,
                                  nullptr);
        LogLine("draw: descriptor update done");
        fn.vkCmdBindDescriptorSets(command_buffer,
                                  VK_PIPELINE_BIND_POINT_GRAPHICS,
                                  pipeline_layout, 1, 1, &sampler_set, 0,
                                  nullptr);
    }
    if (descriptor_set != VK_NULL_HANDLE) {
        fn.vkCmdBindDescriptorSets(command_buffer,
                                  VK_PIPELINE_BIND_POINT_GRAPHICS,
                                  pipeline_layout, 0, 1, &descriptor_set, 0,
                                  nullptr);
    }
    vk::BufferAllocation vertex_buffer;
    bool vertex_bound = false;
    if (has_vertices) {
        vertex_buffer = State().device->CreateBuffer(
            g_vertex_data.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &message, true);
        if (vertex_buffer.mapped != nullptr) {
            std::memcpy(vertex_buffer.mapped, g_vertex_data.data(),
                        g_vertex_data.size());
            const VkDeviceSize vertex_offset = 0;
            fn.vkCmdBindVertexBuffers(command_buffer, 0, 1,
                                      &vertex_buffer.buffer, &vertex_offset);
            vertex_bound = true;
        }
    }
    fn.vkCmdDraw(command_buffer, 3, 1, 0, 0);
    fn.vkCmdEndRenderPass(command_buffer);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {mirror.width, mirror.height, 1};
    fn.vkCmdCopyImageToBuffer(command_buffer, mirror.image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              readback.buffer, 1, &copy);
    fn.vkEndCommandBuffer(command_buffer);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command_buffer;
    const VkResult submit_result =
        fn.vkQueueSubmit(State().device->queue(), 1, &submit, VK_NULL_HANDLE);
    State().device->WaitIdle();
    unsigned long long checksum = 0;
    if (submit_result == VK_SUCCESS && readback.mapped != nullptr) {
        const auto* bytes = static_cast<const unsigned char*>(readback.mapped);
        checksum = 0xcbf29ce484222325ull;
        for (size_t i = 0;
             i < static_cast<size_t>(mirror.width) * mirror.height * 4; ++i) {
            checksum ^= bytes[i];
            checksum *= 0x100000001b3ull;
        }
        if (FILE* dump = nullptr;
            _wfopen_s(&dump, L"vultra-d3d12-translated.bin", L"wb") == 0 &&
            dump != nullptr) {
            std::fwrite(bytes, 1,
                        static_cast<size_t>(mirror.width) * mirror.height * 4,
                        dump);
            std::fclose(dump);
        }
        g_last_width = mirror.width;
        g_last_height = mirror.height;
        g_last_pixels.resize(static_cast<size_t>(mirror.width) * mirror.height);
        for (size_t i = 0; i < g_last_pixels.size(); ++i) {
            g_last_pixels[i] = static_cast<uint32_t>(bytes[i * 4 + 0]) |
                              (static_cast<uint32_t>(bytes[i * 4 + 1]) << 8) |
                              (static_cast<uint32_t>(bytes[i * 4 + 2]) << 16) |
                              (static_cast<uint32_t>(bytes[i * 4 + 3]) << 24);
        }
        const size_t center = (static_cast<size_t>(mirror.height) / 2 *
                                   mirror.width +
                               mirror.width / 2) * 4;
        const size_t last = static_cast<size_t>(mirror.height - 1) *
                                mirror.width * 4 +
                            static_cast<size_t>(mirror.width - 1) * 4;
        float v0[3] = {0.0f, 0.0f, 0.0f};
        if (g_vertex_data.size() >= 12) {
            std::memcpy(v0, g_vertex_data.data(), sizeof(v0));
        }
        if (error != nullptr && error_size > 0) {
            std::snprintf(error, error_size,
                          "first=%u,%u,%u,%u center=%u,%u,%u,%u last=%u,%u,%u,%u "
                          "vb=%d stride=%u v0=%.2f,%.2f,%.2f",
                          bytes[0], bytes[1], bytes[2], bytes[3],
                          bytes[center + 0], bytes[center + 1],
                          bytes[center + 2], bytes[center + 3], bytes[last + 0],
                          bytes[last + 1], bytes[last + 2], bytes[last + 3],
                          vertex_bound ? 1 : 0, g_vertex_stride, v0[0], v0[1],
                          v0[2]);
        }
    }
    if (has_uav && submit_result == VK_SUCCESS) {
        auto uav_readback = State().device->CreateBuffer(
            static_cast<size_t>(g_uav_width) * g_uav_height * 4,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &message, true);
        if (uav_readback.buffer) {
            const auto& record_fn = State().device->fn();
            VkCommandBuffer readback_buffer =
                State().device->AllocateCommandBuffer(&message);
            VkCommandBufferBeginInfo readback_begin{
                VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            record_fn.vkBeginCommandBuffer(readback_buffer, &readback_begin);
            VkImageMemoryBarrier uav_to_src{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            uav_to_src.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            uav_to_src.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            uav_to_src.image = uav_image.image;
            uav_to_src.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            uav_to_src.subresourceRange.levelCount = 1;
            uav_to_src.subresourceRange.layerCount = 1;
            uav_to_src.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            uav_to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            uav_to_src.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            uav_to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            record_fn.vkCmdPipelineBarrier(
                readback_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                &uav_to_src);
            VkBufferImageCopy uav_copy{};
            uav_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            uav_copy.imageSubresource.layerCount = 1;
            uav_copy.imageExtent = {g_uav_width, g_uav_height, 1};
            record_fn.vkCmdCopyImageToBuffer(
                readback_buffer, uav_image.image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, uav_readback.buffer, 1,
                &uav_copy);
            record_fn.vkEndCommandBuffer(readback_buffer);
            VkSubmitInfo uav_submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            uav_submit.commandBufferCount = 1;
            uav_submit.pCommandBuffers = &readback_buffer;
            record_fn.vkQueueSubmit(State().device->queue(), 1, &uav_submit,
                                    VK_NULL_HANDLE);
            State().device->WaitIdle();
            State().device->FreeCommandBuffer(readback_buffer);
            const auto* uav_bytes =
                static_cast<const unsigned char*>(uav_readback.mapped);
            unsigned long long uav_checksum = 0xcbf29ce484222325ull;
            for (size_t i = 0;
                 i < static_cast<size_t>(g_uav_width) * g_uav_height * 4; ++i) {
                uav_checksum ^= uav_bytes[i];
                uav_checksum *= 0x100000001b3ull;
            }
            char uav_line[160] = {};
            std::snprintf(uav_line, sizeof(uav_line),
                          "UAV vulkan checksum=0x%016llX first=%u,%u,%u,%u",
                          uav_checksum, uav_bytes[0], uav_bytes[1], uav_bytes[2],
                          uav_bytes[3]);
            LogLine(uav_line);
            State().device->DestroyBuffer(uav_readback);
        }
    }
    State().device->FreeCommandBuffer(command_buffer);
    State().device->DestroyBuffer(readback);
    if (vertex_buffer.buffer != VK_NULL_HANDLE) {
        // Only safe after the submission completed.
        State().device->DestroyBuffer(vertex_buffer);
    }
    fn.vkDestroyPipeline(device, pipeline, nullptr);
    fn.vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
    fn.vkDestroyFramebuffer(device, framebuffer, nullptr);
    fn.vkDestroyRenderPass(device, render_pass, nullptr);
    if (texture_sampler != VK_NULL_HANDLE) {
        fn.vkDestroySampler(device, texture_sampler, nullptr);
    }
    if (sampler_pool != VK_NULL_HANDLE) {
        fn.vkDestroyDescriptorPool(device, sampler_pool, nullptr);
    }
    if (sampler_set_layout != VK_NULL_HANDLE) {
        fn.vkDestroyDescriptorSetLayout(device, sampler_set_layout, nullptr);
    }
    if (texture_staging.buffer != VK_NULL_HANDLE) {
        State().device->DestroyBuffer(texture_staging);
    }
    if (texture_image.image != VK_NULL_HANDLE) {
        State().device->DestroyImage(texture_image);
    }
    if (uav_image.image != VK_NULL_HANDLE) {
        State().device->DestroyImage(uav_image);
    }
    if (descriptor_pool != VK_NULL_HANDLE) {
        fn.vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
    }
    if (constant_buffer.buffer != VK_NULL_HANDLE) {
        State().device->DestroyBuffer(constant_buffer);
    }
    if (set_layout != VK_NULL_HANDLE) {
        fn.vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
    }
    fn.vkDestroyShaderModule(device, vs, nullptr);
    fn.vkDestroyShaderModule(device, ps, nullptr);
    return checksum;
}

// Clears a mirrored image to the given color, like a D3D12 render-target clear.
extern "C" __declspec(dllexport) int vultra_d3d12_clear_image(
    unsigned long long id, float red, float green, float blue, float alpha) {
    std::lock_guard<std::mutex> lock(State().mutex);
    const auto found = g_mirrors.find(id);
    if (found == g_mirrors.end() || found->second.is_buffer ||
        State().device == nullptr) {
        return -1;
    }
    const auto& fn = State().device->fn();
    std::string message;
    VkCommandBuffer command_buffer =
        State().device->AllocateCommandBuffer(&message);
    if (command_buffer == VK_NULL_HANDLE) return -1;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    fn.vkBeginCommandBuffer(command_buffer, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = found->second.image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    VkClearColorValue color{};
    color.float32[0] = red;
    color.float32[1] = green;
    color.float32[2] = blue;
    color.float32[3] = alpha;
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdClearColorImage(command_buffer, found->second.image.image,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1,
                            &range);
    fn.vkEndCommandBuffer(command_buffer);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command_buffer;
    const VkResult submit_result =
        fn.vkQueueSubmit(State().device->queue(), 1, &submit, VK_NULL_HANDLE);
    State().device->WaitIdle();
    State().device->FreeCommandBuffer(command_buffer);
    return submit_result == VK_SUCCESS ? 0 : -1;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    (void)reason;
    // Deliberately no Vulkan teardown here: the loader may already be
    // shutting down when this DLL detaches. The process exit reclaims it.
    return TRUE;
}
