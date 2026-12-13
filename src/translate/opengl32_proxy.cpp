// Vultra OpenGL proxy.
//
// The .def file re-exports the complete opengl32 export surface as forwarders
// to `opengl32_real.dll` (a copy of the system DLL staged beside the
// application), so GDI's pixel-format path and the ICD keep working. Only
// glDrawElements is implemented here: it forwards to the real function, logs
// the draw and, when VULTRA_GL_CAPTURE_DIR is set, records the framebuffer, the
// bound program's GLSL sources, the vertex/index buffers, the attribute layout
// and a Vultra-format manifest for the first draw. It is staged beside an
// application as opengl32.dll and never installed over the system DLL.

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

HMODULE RealModule() {
    static HMODULE module = LoadLibraryW(L"opengl32_real.dll");
    return module;
}

bool CaptureDirectory(char* path, DWORD size) {
    const DWORD length =
        GetEnvironmentVariableA("VULTRA_GL_CAPTURE_DIR", path, size);
    if (length == 0 || length >= size) return false;
    CreateDirectoryA(path, nullptr);
    return true;
}

void LogLine(const std::string& line) {
    char path[MAX_PATH] = {};
    if (!CaptureDirectory(path, MAX_PATH)) return;
    const std::string file = std::string(path) + "\\capture.txt";
    HANDLE handle = CreateFileA(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
                                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written,
              nullptr);
    CloseHandle(handle);
}

void WriteCaptureBytes(const std::string& relative, const void* data,
                       size_t size) {
    char path[MAX_PATH] = {};
    if (!CaptureDirectory(path, MAX_PATH)) return;
    const std::string file = std::string(path) + "\\" + relative;
    const size_t slash = file.find_last_of('\\');
    if (slash != std::string::npos) {
        CreateDirectoryA(file.substr(0, slash).c_str(), nullptr);
    }
    HANDLE handle = CreateFileA(file.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(handle, data, static_cast<DWORD>(size), &written, nullptr);
    CloseHandle(handle);
}

uint64_t Fnv1a(const std::string& text) {
    uint64_t hash = 0xcbf29ce484222325ull;
    for (const char ch : text) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= 0x100000001b3ull;
    }
    return hash;
}

using GetIntegervFn = void(WINAPI*)(unsigned, int*);
using GetTexLevelParameterivFn = void(WINAPI*)(unsigned, int, unsigned, int*);
using ReadPixelsFn = void(WINAPI*)(int, int, int, int, unsigned, unsigned, void*);
using GetProgramivFn = void(WINAPI*)(unsigned, unsigned, int*);
using GetAttachedShadersFn = void(WINAPI*)(unsigned, unsigned, int*, unsigned*);
using GetShaderivFn = void(WINAPI*)(unsigned, unsigned, int*);
using GetShaderSourceFn = void(WINAPI*)(unsigned, int, int*, char*);
using WglGetProcAddressFn = PROC(WINAPI*)(LPCSTR);

struct GeometryCapture {
    std::string layout;
    std::vector<unsigned char> vb;
    std::vector<unsigned char> ib;
    int stride = 0;
    unsigned elements = 0;
};

// GL 2.0+ entry points are not exports of opengl32.dll; resolve them through
// the real wglGetProcAddress.
template <typename T>
T GlProc(const char* name) {
    static const auto real = RealModule() != nullptr
                                ? reinterpret_cast<WglGetProcAddressFn>(
                                      GetProcAddress(RealModule(),
                                                     "wglGetProcAddress"))
                                : nullptr;
    return real != nullptr ? reinterpret_cast<T>(real(name)) : T{};
}

bool CaptureGeometry(GeometryCapture* out) {
    using GetBufferParameterivFn = void(WINAPI*)(unsigned, unsigned, int*);
    using GetBufferSubDataFn = void(WINAPI*)(unsigned, int, int, void*);
    using GetVertexAttribivFn = void(WINAPI*)(unsigned, unsigned, int*);
    using GetVertexAttribPointervFn = void(WINAPI*)(unsigned, unsigned, void**);
    const auto get_integer = reinterpret_cast<GetIntegervFn>(
        GetProcAddress(RealModule(), "glGetIntegerv"));
    const auto get_buffer_parameteriv =
        GlProc<GetBufferParameterivFn>("glGetBufferParameteriv");
    const auto get_buffer_sub_data =
        GlProc<GetBufferSubDataFn>("glGetBufferSubData");
    const auto get_attrib_iv = GlProc<GetVertexAttribivFn>("glGetVertexAttribiv");
    const auto get_attrib_pointer =
        GlProc<GetVertexAttribPointervFn>("glGetVertexAttribPointerv");
    if (!get_integer || !get_buffer_parameteriv || !get_buffer_sub_data ||
        !get_attrib_iv || !get_attrib_pointer) {
        return false;
    }
    int array_buffer = 0;
    int element_buffer = 0;
    get_integer(0x8894 /* ARRAY_BUFFER_BINDING */, &array_buffer);
    get_integer(0x8895 /* ELEMENT_ARRAY_BUFFER_BINDING */, &element_buffer);
    if (array_buffer == 0 || element_buffer == 0) return false;
    int vb_size = 0;
    int ib_size = 0;
    get_buffer_parameteriv(0x8892 /* ARRAY_BUFFER */, 0x8764 /* BUFFER_SIZE */,
                           &vb_size);
    get_buffer_parameteriv(0x8893 /* ELEMENT_ARRAY_BUFFER */, 0x8764, &ib_size);
    if (vb_size <= 0 || ib_size <= 0 || vb_size > 16 * 1024 * 1024 ||
        ib_size > 16 * 1024 * 1024) {
        return false;
    }
    out->vb.resize(static_cast<size_t>(vb_size));
    out->ib.resize(static_cast<size_t>(ib_size));
    get_buffer_sub_data(0x8892, 0, vb_size, out->vb.data());
    get_buffer_sub_data(0x8893, 0, ib_size, out->ib.data());
    const auto format_for = [](int type, int size) -> int {
        if (type == 0x1406 /* FLOAT */) {
            if (size == 1) return 41;
            if (size == 2) return 16;
            if (size == 3) return 6;
            if (size == 4) return 2;
        }
        return 0;
    };
    for (unsigned location = 0; location < 8; ++location) {
        int enabled = 0;
        int size = 0;
        int stride = 0;
        int type = 0;
        void* pointer = nullptr;
        get_attrib_iv(location, 0x8622 /* ENABLED */, &enabled);
        if (enabled == 0) continue;
        get_attrib_iv(location, 0x8623 /* SIZE */, &size);
        get_attrib_iv(location, 0x8624 /* STRIDE */, &stride);
        get_attrib_iv(location, 0x8625 /* TYPE */, &type);
        get_attrib_pointer(location, 0x8645 /* POINTER */, &pointer);
        const int format = format_for(type, size);
        if (format == 0) continue;
        if (out->elements == 0) out->stride = stride;
        ++out->elements;
        out->layout +=
            "semantic=ATTRIB semantic_index=" + std::to_string(location) +
            " format=" + std::to_string(format) + " slot=0 offset=" +
            std::to_string(reinterpret_cast<uintptr_t>(pointer)) +
            " classification=0 step=0\n";
    }
    return out->elements != 0;
}

// Writes shaders/manifest.txt plus shader_<n>_<stage>.glsl and returns the
// source hashes. OpenGL has no DXBC container, so sources are stored as text.
void CaptureShaders(uint64_t* vs_hash, uint64_t* ps_hash) {
    const auto get_integer = reinterpret_cast<GetIntegervFn>(
        GetProcAddress(RealModule(), "glGetIntegerv"));
    const auto get_programiv = GlProc<GetProgramivFn>("glGetProgramiv");
    const auto get_attached = GlProc<GetAttachedShadersFn>("glGetAttachedShaders");
    const auto get_shaderiv = GlProc<GetShaderivFn>("glGetShaderiv");
    const auto get_shader_source =
        GlProc<GetShaderSourceFn>("glGetShaderSource");
    if (!get_integer || !get_programiv || !get_attached || !get_shaderiv ||
        !get_shader_source) {
        return;
    }
    int program = 0;
    get_integer(0x8B8D /* CURRENT_PROGRAM */, &program);
    if (program == 0) return;
    int attached = 0;
    get_programiv(static_cast<unsigned>(program), 0x8B85 /* ATTACHED_SHADERS */,
                  &attached);
    if (attached <= 0 || attached > 8) return;
    unsigned shaders[8] = {};
    int returned = 0;
    get_attached(static_cast<unsigned>(program), static_cast<unsigned>(attached),
                 &returned, shaders);
    std::string manifest;
    int index = 0;
    for (int i = 0; i < returned; ++i) {
        int type = 0;
        get_shaderiv(shaders[i], 0x8B4F /* SHADER_TYPE */, &type);
        const char* stage = type == 0x8B31 /* VERTEX_SHADER */
                                ? "vs"
                                : (type == 0x8B30 /* FRAGMENT_SHADER */ ? "ps"
                                                                      : nullptr);
        if (stage == nullptr) continue;
        int length = 0;
        get_shaderiv(shaders[i], 0x8B88 /* SHADER_SOURCE_LENGTH */, &length);
        if (length <= 0 || length > 64 * 1024) continue;
        std::vector<char> source(static_cast<size_t>(length) + 1, 0);
        int written = 0;
        get_shader_source(shaders[i], length, &written, source.data());
        const std::string text(source.data(),
                               written > 0 ? static_cast<size_t>(written) : 0);
        char name[64] = {};
        std::snprintf(name, sizeof(name), "shaders\\shader_%d_%s.glsl",
                      index, stage);
        WriteCaptureBytes(name, text.data(), text.size());
        char line[256] = {};
        std::snprintf(line, sizeof(line),
                      "stage=%s file=shader_%d_%s.glsl size=%u hash=0x%016llx\n",
                      stage, index, stage, static_cast<unsigned>(text.size()),
                      static_cast<unsigned long long>(Fnv1a(text)));
        manifest += line;
        if (stage[0] == 'v') {
            *vs_hash = Fnv1a(text);
        } else {
            *ps_hash = Fnv1a(text);
        }
        ++index;
    }
    if (!manifest.empty()) {
        WriteCaptureBytes("shaders\\manifest.txt", manifest.data(),
                          manifest.size());
    }
}

uint32_t MapBlendFactor(int gl_factor) {
    switch (gl_factor) {
    case 0x0000: return 1;   // ZERO
    case 0x0001: return 2;   // ONE
    case 0x0300: return 4;   // SRC_COLOR
    case 0x0301: return 3;   // ONE_MINUS_SRC_COLOR
    case 0x0302: return 5;   // SRC_ALPHA
    case 0x0303: return 6;   // ONE_MINUS_SRC_ALPHA
    case 0x0304: return 8;   // DST_ALPHA
    case 0x0305: return 7;   // ONE_MINUS_DST_ALPHA
    case 0x0306: return 10;  // DST_COLOR
    case 0x0307: return 9;   // ONE_MINUS_DST_COLOR
    default: return 2;      // ONE
    }
}

uint32_t MapStencilOp(int gl_op) {
    switch (gl_op) {
    case 0x1E00: return 1;  // KEEP
    case 0x0000: return 2;  // ZERO
    case 0x1E01: return 3;  // REPLACE
    case 0x1E02: return 7;  // INCR
    case 0x1E03: return 8;  // DECR
    case 0x150A: return 6;  // INVERT
    case 0x8507: return 4;  // INCR_WRAP -> INCR_SAT
    case 0x8508: return 5;  // DECR_WRAP -> DECR_SAT
    default: return 1;
    }
}

uint32_t MapDepthFunc(int gl_func) {
    switch (gl_func) {
    case 0x0200: return 1;  // NEVER
    case 0x0201: return 2;  // LESS
    case 0x0202: return 3;  // EQUAL
    case 0x0203: return 4;  // LEQUAL
    case 0x0204: return 5;  // GREATER
    case 0x0205: return 6;  // NOTEQUAL
    case 0x0206: return 7;  // GEQUAL
    default: return 8;     // ALWAYS
    }
}

uint32_t MapSamplerFilter(int gl_min, int gl_mag) {
    const bool min_linear = gl_min == 0x2601 || gl_min == 0x2701 ||
                            gl_min == 0x2703;
    const bool mag_linear = gl_mag == 0x2601;
    if (min_linear && mag_linear) return 21;  // MIN_MAG_MIP_LINEAR
    if (mag_linear) return 20;                // MIN_MAG_LINEAR_MIP_POINT
    return 0;                                // MIN_MAG_MIP_POINT
}

} // namespace

using DrawFn = void(WINAPI*)(unsigned int, int, unsigned int, const void*);
using DrawBaseVertexFn = void(WINAPI*)(unsigned int, int, unsigned int,
                                       const void*, int);

DrawFn RealDrawElements() {
    static const auto fn = RealModule() != nullptr
                               ? reinterpret_cast<DrawFn>(
                                     GetProcAddress(RealModule(), "glDrawElements"))
                               : nullptr;
    return fn;
}

DrawBaseVertexFn RealDrawElementsBaseVertex() {
    static const auto real = RealModule() != nullptr
                                 ? reinterpret_cast<WglGetProcAddressFn>(
                                       GetProcAddress(RealModule(),
                                                      "wglGetProcAddress"))
                                 : nullptr;
    static const auto fn =
        real != nullptr
            ? reinterpret_cast<DrawBaseVertexFn>(
                  real("glDrawElementsBaseVertex"))
            : nullptr;
    return fn;
}

void WINAPI ForwardDrawElements(unsigned int mode, int count, unsigned int type,
                         const void* indices, int /*base_vertex*/) {
    if (const auto fn = RealDrawElements()) fn(mode, count, type, indices);
}

void WINAPI ForwardDrawElementsBaseVertex(unsigned int mode, int count,
                                   unsigned int type, const void* indices,
                                   int base_vertex) {
    if (const auto fn = RealDrawElementsBaseVertex()) {
        fn(mode, count, type, indices, base_vertex);
    }
}

// Shared capture path; `forward` performs the real draw for the calling entry
// point and `base_vertex` is recorded in the manifest.
void DrawElementsCapture(unsigned int mode, int count, unsigned int type,
                         const void* indices, int base_vertex,
                         void (WINAPI* forward)(unsigned int, int, unsigned int,
                                                const void*, int)) {
    static unsigned draw_ordinal = 0;
    static bool captured = false;
    const unsigned this_draw = draw_ordinal++;
    unsigned target_draw = 1;
    {
        char index_text[16] = {};
        const DWORD index_length =
            GetEnvironmentVariableA("VULTRA_GL_CAPTURE_INDEX", index_text, 16);
        if (index_length > 0 && index_length < 16) {
            const unsigned parsed = static_cast<unsigned>(std::strtoul(index_text, nullptr, 10));
            if (parsed > 0) target_draw = parsed;
        }
    }
    char line[256] = {};
    std::snprintf(line, sizeof(line),
                  "draw_elements ordinal=%u mode=%u count=%d type=%u indices=%p",
                  this_draw, mode, count, type, indices);
    LogLine(line);

    char capture_path[MAX_PATH] = {};
    const bool capture = !captured && this_draw + 1 == target_draw &&
                         CaptureDirectory(capture_path, MAX_PATH);
    int width = 0;
    int height = 0;
    unsigned rtv_format_value = 28;
    std::vector<unsigned char> before;
    std::vector<unsigned char> before1;
    std::vector<unsigned char> after1;
    bool has_second_target = false;
    std::vector<float> depth_before;
    std::vector<float> depth_after;
    ReadPixelsFn read_pixels = nullptr;
    if (capture) {
        read_pixels = reinterpret_cast<ReadPixelsFn>(
            GetProcAddress(RealModule(), "glReadPixels"));
        const auto get_integer = reinterpret_cast<GetIntegervFn>(
            GetProcAddress(RealModule(), "glGetIntegerv"));
        if (read_pixels != nullptr && get_integer != nullptr) {
            int viewport[4] = {};
            get_integer(0x0BA2 /* VIEWPORT */, viewport);
            width = viewport[2];
            height = viewport[3];
            // The render target extent, not the viewport, defines the image.
            // For an FBO, query the color attachment's texture size; for the
            // default framebuffer fall back to the viewport.
            int fbo = 0;
            get_integer(0x8CA6 /* DRAW_FRAMEBUFFER_BINDING */, &fbo);
            if (fbo != 0) {
                using GetFbAttachmentFn = void(WINAPI*)(unsigned, unsigned,
                                                       unsigned, int*);
                const auto get_fb_attachment = GlProc<GetFbAttachmentFn>(
                    "glGetFramebufferAttachmentParameteriv");
                const auto get_tex_level2 = reinterpret_cast<GetTexLevelParameterivFn>(
                    GetProcAddress(RealModule(), "glGetTexLevelParameteriv"));
                using BindTextureFn = void(WINAPI*)(unsigned, unsigned);
                const auto bind_texture2 = reinterpret_cast<BindTextureFn>(
                    GetProcAddress(RealModule(), "glBindTexture"));
                if (get_fb_attachment != nullptr && get_tex_level2 != nullptr &&
                    bind_texture2 != nullptr) {
                    int object_name = 0;
                    get_fb_attachment(0x8D40 /* FRAMEBUFFER */,
                                      0x8CE0 /* COLOR_ATTACHMENT0 */,
                                      0x8CD1 /* OBJECT_NAME */, &object_name);
                    if (object_name != 0) {
                        int previous = 0;
                        get_integer(0x8069 /* TEXTURE_BINDING_2D */, &previous);
                        bind_texture2(0x0DE1, static_cast<unsigned>(object_name));
                        int attachment_width = 0;
                        int attachment_height = 0;
                        get_tex_level2(0x0DE1, 0, 0x1000, &attachment_width);
                        get_tex_level2(0x0DE1, 0, 0x1001, &attachment_height);
                        bind_texture2(0x0DE1, static_cast<unsigned>(previous));
                        if (attachment_width > 0 && attachment_height > 0) {
                            width = attachment_width;
                            height = attachment_height;
                        }
                        // The render-target format follows the attachment's
                        // internal format (sRGB targets are 29).
                        int internal_format = 0;
                        bind_texture2(0x0DE1, static_cast<unsigned>(object_name));
                        get_tex_level2(0x0DE1, 0, 0x1003 /* INTERNAL_FORMAT */,
                                       &internal_format);
                        bind_texture2(0x0DE1, static_cast<unsigned>(previous));
                        if (internal_format == 0x8C43 /* SRGB8_ALPHA8 */) {
                            // GL only encodes to sRGB while FRAMEBUFFER_SRGB is
                            // enabled; a Vulkan SRGB image always encodes, so
                            // the stored bytes are linear unless GL encoded.
                            using IsEnabledLocalFn = unsigned char(WINAPI*)(unsigned);
                            const auto is_enabled_local = reinterpret_cast<IsEnabledLocalFn>(
                                GetProcAddress(RealModule(), "glIsEnabled"));
                            const bool srgb_write =
                                is_enabled_local != nullptr &&
                                is_enabled_local(0x8DB9 /* FRAMEBUFFER_SRGB */) != 0;
                            rtv_format_value = srgb_write ? 29 : 28;
                        } else if (internal_format == 0x881A /* RGBA16F */) {
                            rtv_format_value = 10;
                        }
                    }
                }
            }
            if (width > 0 && height > 0 && width <= 4096 && height <= 4096) {
                before.resize(static_cast<size_t>(width) * height * 4);
                read_pixels(0, 0, width, height, 0x1908 /* RGBA */,
                            0x1401 /* UNSIGNED_BYTE */, before.data());
                // Second render target, if the framebuffer has one.
                using GetFbAttachFn = void(WINAPI*)(unsigned, unsigned, unsigned,
                                                    int*);
                using ReadBufferFn = void(WINAPI*)(unsigned);
                const auto get_fb_attach =
                    GlProc<GetFbAttachFn>("glGetFramebufferAttachmentParameteriv");
                const auto read_buffer = reinterpret_cast<ReadBufferFn>(
                    GetProcAddress(RealModule(), "glReadBuffer"));
                if (get_fb_attach != nullptr && read_buffer != nullptr) {
                    int object_type = 0;
                    get_fb_attach(0x8D40 /* FRAMEBUFFER */, 0x8CE1 /* ATTACH 1 */,
                                  0x8CD0 /* OBJECT_TYPE */, &object_type);
                    if (object_type != 0) {
                        has_second_target = true;
                        read_buffer(0x8CE1);
                        before1.resize(before.size());
                        read_pixels(0, 0, width, height, 0x1908, 0x1401,
                                    before1.data());
                        read_buffer(0x8CE0);
                    }
                }
                int depth_bits = 0;
                get_integer(0x0D56 /* DEPTH_BITS */, &depth_bits);
                if (depth_bits > 0) {
                    depth_before.resize(static_cast<size_t>(width) * height);
                    read_pixels(0, 0, width, height, 0x1902 /* DEPTH_COMPONENT */,
                                0x1406 /* FLOAT */, depth_before.data());
                }
            }
        }
    }

    if (forward != nullptr) forward(mode, count, type, indices, base_vertex);

    if (before.empty() || read_pixels == nullptr) return;
    std::vector<unsigned char> after(before.size());
    read_pixels(0, 0, width, height, 0x1908, 0x1401, after.data());
    if (has_second_target) {
        using ReadBufferFn = void(WINAPI*)(unsigned);
        const auto read_buffer = reinterpret_cast<ReadBufferFn>(
            GetProcAddress(RealModule(), "glReadBuffer"));
        if (read_buffer != nullptr) {
            read_buffer(0x8CE1);
            after1.resize(before.size());
            read_pixels(0, 0, width, height, 0x1908, 0x1401, after1.data());
            read_buffer(0x8CE0);
        }
    }
    if (!depth_before.empty()) {
        depth_after.resize(depth_before.size());
        read_pixels(0, 0, width, height, 0x1902 /* DEPTH_COMPONENT */,
                    0x1406 /* FLOAT */, depth_after.data());
    }
    WriteCaptureBytes("rtv_before.bin", before.data(), before.size());
    WriteCaptureBytes("rtv_after.bin", after.data(), after.size());
    if (has_second_target) {
        WriteCaptureBytes("rtv1_before.bin", before1.data(), before1.size());
        WriteCaptureBytes("rtv1_after.bin", after1.data(), after1.size());
    }
    const bool has_depth_plane = !depth_before.empty();
    if (has_depth_plane) {
        // The replay expects the D32_FLOAT_S8X24 plane: 4 depth bytes plus
        // 4 stencil/padding bytes per pixel.
        std::vector<unsigned char> before_plane(depth_before.size() * 8, 0);
        std::vector<unsigned char> after_plane(depth_after.size() * 8, 0);
        for (size_t i = 0; i < depth_before.size(); ++i) {
            std::memcpy(before_plane.data() + i * 8, &depth_before[i], 4);
            std::memcpy(after_plane.data() + i * 8, &depth_after[i], 4);
        }
        WriteCaptureBytes("depth_before.bin", before_plane.data(),
                          before_plane.size());
        WriteCaptureBytes("depth_after.bin", after_plane.data(),
                          after_plane.size());
    }
    const bool changed =
        std::memcmp(before.data(), after.data(), before.size()) != 0;
    char summary[256] = {};
    std::snprintf(summary, sizeof(summary),
                  "capture width=%d height=%d bytes=%zu changed=%d", width,
                  height, before.size(), changed ? 1 : 0);
    LogLine(summary);
    captured = true;

    uint64_t vs_hash = 0;
    uint64_t ps_hash = 0;
    CaptureShaders(&vs_hash, &ps_hash);

    GeometryCapture geometry;
    const bool geometry_ok = CaptureGeometry(&geometry);
    if (geometry_ok) {
        WriteCaptureBytes("vb.bin", geometry.vb.data(), geometry.vb.size());
        WriteCaptureBytes("ib.bin", geometry.ib.data(), geometry.ib.size());
        WriteCaptureBytes("input_layout.txt", geometry.layout.data(),
                          geometry.layout.size());
    }

    const auto get_integer = reinterpret_cast<GetIntegervFn>(
        GetProcAddress(RealModule(), "glGetIntegerv"));
    using IsEnabledFn = unsigned char(WINAPI*)(unsigned);
    const auto is_enabled = reinterpret_cast<IsEnabledFn>(
        GetProcAddress(RealModule(), "glIsEnabled"));
    int viewport[4] = {};
    get_integer(0x0BA2 /* VIEWPORT */, viewport);
    int blend_enabled = 0;
    int depth_enabled = 0;
    int scissor_enabled = 0;
    int cull_enabled = 0;
    int depth_func = 0x0201;
    int depth_write = 1;
    int blend_src = 1;
    int blend_dst = 0;
    int blend_src_alpha = 1;
    int blend_dst_alpha = 0;
    int scissor_box[4] = {0, 0, width, height};
    int min_filter = 0x2600;
    int mag_filter = 0x2600;
    int front_face = 0x0901;
    int stencil_test = 0;
    int stencil_func = 0x0207;
    int stencil_ref = 0;
    int stencil_value_mask = 0xFF;
    int stencil_write_mask = 0xFF;
    int stencil_fail = 0x1E00;
    int stencil_zfail = 0x1E00;
    int stencil_pass = 0x1E00;
    int polygon_offset = 0;
    float offset_factor = 0.0f;
    float offset_units = 0.0f;
    if (is_enabled != nullptr) {
        polygon_offset = is_enabled(0x8037 /* POLYGON_OFFSET_FILL */) ? 1 : 0;
    }
    if (get_integer != nullptr) {
        get_integer(0x0B46 /* FRONT_FACE */, &front_face);
        get_integer(0x0B92 /* STENCIL_FUNC */, &stencil_func);
        get_integer(0x0B97 /* STENCIL_REF */, &stencil_ref);
        get_integer(0x0B93 /* STENCIL_VALUE_MASK */, &stencil_value_mask);
        get_integer(0x0B98 /* STENCIL_WRITEMASK */, &stencil_write_mask);
        get_integer(0x0B94 /* STENCIL_FAIL */, &stencil_fail);
        get_integer(0x0B95 /* STENCIL_PASS_DEPTH_FAIL */, &stencil_zfail);
        get_integer(0x0B96 /* STENCIL_PASS_DEPTH_PASS */, &stencil_pass);
    }
    if (is_enabled != nullptr && is_enabled(0x0B90 /* STENCIL_TEST */)) {
        stencil_test = 1;
    }
    using GetFloatvFn = void(WINAPI*)(unsigned, float*);
    const auto get_floatv = reinterpret_cast<GetFloatvFn>(
        GetProcAddress(RealModule(), "glGetFloatv"));
    if (polygon_offset && get_floatv != nullptr) {
        get_floatv(0x2A00 /* POLYGON_OFFSET_FACTOR */, &offset_factor);
        get_floatv(0x2A01 /* POLYGON_OFFSET_UNITS */, &offset_units);
    }
    using GetTexParameterivFn = void(WINAPI*)(unsigned, unsigned, int*);
    const auto get_tex_parameter = reinterpret_cast<GetTexParameterivFn>(
        GetProcAddress(RealModule(), "glGetTexParameteriv"));
    if (is_enabled != nullptr) {
        blend_enabled = is_enabled(0x0BE2 /* BLEND */) ? 1 : 0;
        depth_enabled = is_enabled(0x0B71 /* DEPTH_TEST */) ? 1 : 0;
        scissor_enabled = is_enabled(0x0C11 /* SCISSOR_TEST */) ? 1 : 0;
        cull_enabled = is_enabled(0x0B44 /* CULL_FACE */) ? 1 : 0;
    }
    get_integer(0x0B72 /* DEPTH_WRITEMASK */, &depth_write);
    get_integer(0x0B74 /* DEPTH_FUNC */, &depth_func);
    if (scissor_enabled) get_integer(0x0C10 /* SCISSOR_BOX */, scissor_box);
    if (blend_enabled) {
        get_integer(0x80C9 /* BLEND_SRC_RGB */, &blend_src);
        get_integer(0x80C8 /* BLEND_DST_RGB */, &blend_dst);
        get_integer(0x80CB /* BLEND_SRC_ALPHA */, &blend_src_alpha);
        get_integer(0x80CA /* BLEND_DST_ALPHA */, &blend_dst_alpha);
    }
    if (get_tex_parameter != nullptr) {
        get_tex_parameter(0x0DE1, 0x2801 /* TEXTURE_MIN_FILTER */, &min_filter);
        get_tex_parameter(0x0DE1, 0x2800 /* TEXTURE_MAG_FILTER */, &mag_filter);
    }

    // Texture units 0-3 when 2D textures are bound.
    int texture_width = 0;
    int texture_height = 0;
    int texture_ok = 0;
    {
        using GetTexImageFn = void(WINAPI*)(unsigned, int, unsigned, unsigned, void*);
        using ActiveTextureFn = void(WINAPI*)(unsigned);
        // GL 1.1 core functions: direct opengl32 exports, not wgl ones.
        const auto get_tex_level = reinterpret_cast<GetTexLevelParameterivFn>(
            GetProcAddress(RealModule(), "glGetTexLevelParameteriv"));
        const auto get_tex_image = reinterpret_cast<GetTexImageFn>(
            GetProcAddress(RealModule(), "glGetTexImage"));
        const auto active_texture = GlProc<ActiveTextureFn>("glActiveTexture");
        if (get_tex_level != nullptr && get_tex_image != nullptr &&
            active_texture != nullptr) {
            int previous_unit = 0x84C0;
            get_integer(0x84E0 /* ACTIVE_TEXTURE */, &previous_unit);
            std::string slots;
            std::string samplers;
            // The sampler register sN may be assigned any texture unit, so
            // read the unit from the program instead of assuming sN == N.
            using GetUniformLocationFn = int(WINAPI*)(unsigned, const char*);
            using GetUniformivFn = void(WINAPI*)(unsigned, int, int*);
            const auto get_uniform_location =
                GlProc<GetUniformLocationFn>("glGetUniformLocation");
            const auto get_uniform_iv = GlProc<GetUniformivFn>("glGetUniformiv");
            int program = 0;
            get_integer(0x8B8D /* CURRENT_PROGRAM */, &program);
            for (unsigned unit = 0; unit < 8; ++unit) {
                unsigned sampler_unit = unit;
                if (program != 0 && get_uniform_location != nullptr &&
                    get_uniform_iv != nullptr) {
                    char sampler_name[8] = {};
                    std::snprintf(sampler_name, sizeof(sampler_name), "s%u", unit);
                    const int location =
                        get_uniform_location(static_cast<unsigned>(program),
                                             sampler_name);
                    if (location >= 0) {
                        int value = static_cast<int>(unit);
                        get_uniform_iv(static_cast<unsigned>(program), location,
                                       &value);
                        if (value >= 0 && value < 16) {
                            sampler_unit = static_cast<unsigned>(value);
                        }
                    }
                }
                active_texture(0x84C0 /* TEXTURE0 */ + sampler_unit);
                // Texture parameters are texture-object state: read them
                // with glGetTexParameteriv (glGetIntegerv is invalid here).
                using GetTexParameterivFn = void(WINAPI*)(unsigned, unsigned, int*);
                const auto get_tex_parameter_unit =
                    reinterpret_cast<GetTexParameterivFn>(
                        GetProcAddress(RealModule(), "glGetTexParameteriv"));
                int bound_texture = 0;
                get_integer(0x8069 /* TEXTURE_BINDING_2D */, &bound_texture);
                int bound_cube = 0;
                get_integer(0x8514 /* TEXTURE_BINDING_CUBE_MAP */, &bound_cube);
                if (bound_cube != 0 && get_tex_level != nullptr &&
                    get_tex_image != nullptr) {
                    // Cube map: one mip level, six faces.
                    int face_width = 0;
                    int face_height = 0;
                    get_tex_level(0x8515 /* CUBE_MAP_POSITIVE_X */, 0, 0x1000,
                                  &face_width);
                    get_tex_level(0x8515, 0, 0x1001, &face_height);
                    if (face_width > 0 && face_height > 0 &&
                        face_width <= 4096 && face_height <= 4096) {
                        const size_t face_row = static_cast<size_t>(face_width) * 4;
                        std::vector<unsigned char> cube_chain(
                            face_row * face_height * 6);
                        for (unsigned face = 0; face < 6; ++face) {
                            std::vector<unsigned char> face_pixels(
                                face_row * face_height);
                            get_tex_image(0x8515 + face, 0, 0x1908, 0x1401,
                                          face_pixels.data());
                            for (int row = 0; row < face_height; ++row) {
                                std::memcpy(
                                    cube_chain.data() +
                                        (static_cast<size_t>(face) * face_height +
                                         row) *
                                            face_row,
                                    face_pixels.data() +
                                        static_cast<size_t>(face_height - 1 - row) *
                                            face_row,
                                    face_row);
                            }
                        }
                        const std::string cube_base =
                            "texture_slot" + std::to_string(unit);
                        WriteCaptureBytes(cube_base + ".bin", cube_chain.data(),
                                          cube_chain.size());
                        WriteCaptureBytes(cube_base + "_chain.bin",
                                          cube_chain.data(), cube_chain.size());
                        slots += "slot=" + std::to_string(unit) +
                                 " unit=" + std::to_string(sampler_unit) +
                                 " ok=1 format=28 width=" +
                                 std::to_string(face_width) + " height=" +
                                 std::to_string(face_height) +
                                 " mips=1 srv_most=0 srv_mips=1 dim=9 array=6 "
                                 "samples=1 file=" + cube_base + ".bin chain=" +
                                 cube_base + "_chain.bin\n";
                        int cube_min = 0x2600;
                        int cube_mag = 0x2600;
                        int cube_wrap_s = 0x2901;
                        int cube_wrap_t = 0x2901;
                        if (get_tex_parameter_unit != nullptr) {
                            get_tex_parameter_unit(0x8513, 0x2801, &cube_min);
                            get_tex_parameter_unit(0x8513, 0x2800, &cube_mag);
                            get_tex_parameter_unit(0x8513, 0x2802, &cube_wrap_s);
                            get_tex_parameter_unit(0x8513, 0x2803, &cube_wrap_t);
                        }
                        const auto cube_address = [](int gl_wrap) -> int {
                            switch (gl_wrap) {
                            case 0x2901: return 1;
                            case 0x8370: return 2;
                            case 0x812F: return 3;
                            default: return 1;
                            }
                        };
                        samplers += "slot=" + std::to_string(unit) +
                                    " ok=1 filter=" +
                                    std::to_string(MapSamplerFilter(cube_min,
                                                                    cube_mag)) +
                                    " address_u=" +
                                    std::to_string(cube_address(cube_wrap_s)) +
                                    " address_v=" +
                                    std::to_string(cube_address(cube_wrap_t)) +
                                    " address_w=1 max_aniso=0 min_lod=-1000.000000 "
                                    "max_lod=1000.000000 comparison=0 border=0\n";
                        continue;
                    }
                }
                if (bound_texture == 0) continue;
                int unit_width = 0;
                int unit_height = 0;
                get_tex_level(0x0DE1 /* TEXTURE_2D */, 0, 0x1000 /* WIDTH */,
                              &unit_width);
                get_tex_level(0x0DE1, 0, 0x1001 /* HEIGHT */, &unit_height);
                if (unit_width <= 0 || unit_height <= 0 || unit_width > 4096 ||
                    unit_height > 4096) {
                    continue;
                }
                // Every mip level goes into the chain file; mip 0 is the
                // single-level data file. OpenGL textures are bottom-up, so
                // each level's rows are flipped for the Vulkan replay.
                std::vector<unsigned char> mip0;
                std::vector<unsigned char> chain;
                int unit_mips = 0;
                for (; unit_mips < 16; ++unit_mips) {
                    int level_width = 0;
                    int level_height = 0;
                    get_tex_level(0x0DE1, unit_mips, 0x1000, &level_width);
                    get_tex_level(0x0DE1, unit_mips, 0x1001, &level_height);
                    if (level_width <= 0 || level_height <= 0 ||
                        level_width > 4096 || level_height > 4096) {
                        break;
                    }
                    std::vector<unsigned char> level_pixels(
                        static_cast<size_t>(level_width) * level_height * 4);
                    get_tex_image(0x0DE1, unit_mips, 0x1908, 0x1401,
                                  level_pixels.data());
                    const size_t level_row = static_cast<size_t>(level_width) * 4;
                    const size_t chain_offset = chain.size();
                    chain.resize(chain.size() +
                                 static_cast<size_t>(level_height) * level_row);
                    for (int row = 0; row < level_height; ++row) {
                        std::memcpy(
                            chain.data() + chain_offset +
                                static_cast<size_t>(row) * level_row,
                            level_pixels.data() +
                                static_cast<size_t>(level_height - 1 - row) *
                                    level_row,
                            level_row);
                    }
                }
                if (unit_mips == 0) continue;
                const size_t mip0_bytes =
                    static_cast<size_t>(unit_width) * unit_height * 4;
                mip0.assign(chain.begin(),
                            chain.begin() + static_cast<std::ptrdiff_t>(mip0_bytes));
                const std::string base = "texture_slot" +
                                         std::to_string(unit);
                WriteCaptureBytes(base + ".bin", mip0.data(), mip0.size());
                WriteCaptureBytes(base + "_chain.bin", chain.data(),
                                  chain.size());
                if (unit == 0) {
                    texture_ok = 1;
                    texture_width = unit_width;
                    texture_height = unit_height;
                    WriteCaptureBytes("texture.bin", mip0.data(), mip0.size());
                    WriteCaptureBytes("texture_chain.bin", chain.data(),
                                      chain.size());
                }
                slots += "slot=" + std::to_string(unit) +
                         " unit=" + std::to_string(sampler_unit) +
                         " ok=1 format=28 width=" + std::to_string(unit_width) +
                         " height=" + std::to_string(unit_height) +
                         " mips=" + std::to_string(unit_mips) +
                         " srv_most=0 srv_mips=" + std::to_string(unit_mips) +
                         " dim=4 array=1 samples=1 file=texture_slot" +
                         std::to_string(unit) + ".bin chain=texture_slot" +
                         std::to_string(unit) + "_chain.bin\n";
                int unit_min = 0x2600;
                int unit_mag = 0x2600;
                int unit_wrap_s = 0x2901;
                int unit_wrap_t = 0x2901;
                if (get_tex_parameter_unit != nullptr) {
                    get_tex_parameter_unit(0x0DE1, 0x2801 /* MIN_FILTER */, &unit_min);
                    get_tex_parameter_unit(0x0DE1, 0x2800 /* MAG_FILTER */, &unit_mag);
                    get_tex_parameter_unit(0x0DE1, 0x2802 /* WRAP_S */, &unit_wrap_s);
                    get_tex_parameter_unit(0x0DE1, 0x2803 /* WRAP_T */, &unit_wrap_t);
                }
                const auto address_for = [](int gl_wrap) -> int {
                    switch (gl_wrap) {
                    case 0x2901: return 1;  // REPEAT -> WRAP
                    case 0x8370: return 2;  // MIRRORED_REPEAT -> MIRROR
                    case 0x812F: return 3;  // CLAMP_TO_EDGE -> CLAMP
                    case 0x2900: return 3;  // CLAMP -> CLAMP
                    default: return 1;
                    }
                };
                samplers += "slot=" + std::to_string(unit) +
                            " ok=1 filter=" +
                            std::to_string(MapSamplerFilter(unit_min, unit_mag)) +
                            " address_u=" + std::to_string(address_for(unit_wrap_s)) +
                            " address_v=" + std::to_string(address_for(unit_wrap_t)) +
                            " address_w=1 max_aniso=0 min_lod=-1000.000000 "
                            "max_lod=1000.000000 comparison=0 border=0\n";
            }
            active_texture(static_cast<unsigned>(previous_unit));
            if (!slots.empty()) {
                WriteCaptureBytes("texture_slots.txt", slots.data(),
                                  slots.size());
            }
            if (!samplers.empty()) {
                WriteCaptureBytes("sampler_slots.txt", samplers.data(),
                                  samplers.size());
            }
        }
    }
    // Active default-block uniforms, packed into vec4 registers in the order
    // the program reports them. The same registers are written to both stages,
    // so a uniform used by either shader finds its values (simple shaders; a
    // per-stage packing would be needed for complex ones).
    std::vector<unsigned char> uniform_registers(64, 0);
    {
        using GetActiveUniformFn = void(WINAPI*)(unsigned, unsigned, int, int*, int*,
                                                 unsigned*, char*);
        using GetUniformLocationFn = int(WINAPI*)(unsigned, const char*);
        using GetUniformfvFn = void(WINAPI*)(unsigned, int, float*);
        const auto get_programiv2 = GlProc<GetProgramivFn>("glGetProgramiv");
        const auto get_active_uniform =
            GlProc<GetActiveUniformFn>("glGetActiveUniform");
        const auto get_uniform_location =
            GlProc<GetUniformLocationFn>("glGetUniformLocation");
        const auto get_uniform_fv = GlProc<GetUniformfvFn>("glGetUniformfv");
        int program = 0;
        get_integer(0x8B8D /* CURRENT_PROGRAM */, &program);
        LogLine("uniforms: program=" + std::to_string(program) +
                " entries=" + std::to_string(get_programiv2 != nullptr) +
                std::to_string(get_active_uniform != nullptr) +
                std::to_string(get_uniform_location != nullptr) +
                std::to_string(get_uniform_fv != nullptr));
        if (program != 0 && get_programiv2 && get_active_uniform &&
            get_uniform_location && get_uniform_fv) {
            int uniform_count = 0;
            get_programiv2(static_cast<unsigned>(program), 0x8B86 /* ACTIVE_UNIFORMS */,
                           &uniform_count);
            LogLine("uniforms: count=" + std::to_string(uniform_count));
            size_t register_offset = 0;
            for (int i = 0; i < uniform_count && i < 16; ++i) {
                char name[256] = {};
                int name_length = 0;
                int size = 0;
                unsigned type_value = 0;
                get_active_uniform(static_cast<unsigned>(program),
                                   static_cast<unsigned>(i), sizeof(name),
                                   &name_length, &size, &type_value, name);
                const int location =
                    get_uniform_location(static_cast<unsigned>(program), name);
                LogLine("uniform " + std::to_string(i) + " name=" + name +
                        " type=" + std::to_string(type_value) +
                        " size=" + std::to_string(size) +
                        " location=" + std::to_string(location));
                if (location < 0) continue;
                float values[16] = {};
                get_uniform_fv(static_cast<unsigned>(program), location, values);
                LogLine("uniform value " + std::to_string(values[0]) + "," +
                        std::to_string(values[1]) + "," + std::to_string(values[2]) +
                        "," + std::to_string(values[3]));
                if (register_offset + 16 > uniform_registers.size()) break;
                std::memcpy(uniform_registers.data() + register_offset, values, 16);
                register_offset += 16;
            }
        }
    }
    // Uniform block cb0 (the D3D cb0 convention): read the buffer bound to its
    // binding point so block members are captured, not just loose uniforms.
    {
        using GetUniformBlockIndexFn = unsigned(WINAPI*)(unsigned, const char*);
        using GetActiveUniformBlockivFn = void(WINAPI*)(unsigned, unsigned, unsigned,
                                                        int*);
        using GetIntegeri_vFn = void(WINAPI*)(unsigned, unsigned, int*);
        using BindBufferFn = void(WINAPI*)(unsigned, unsigned);
        using GetBufferParameterivFn = void(WINAPI*)(unsigned, unsigned, int*);
        using GetBufferSubDataFn = void(WINAPI*)(unsigned, int, int, void*);
        const auto get_block_index =
            GlProc<GetUniformBlockIndexFn>("glGetUniformBlockIndex");
        const auto get_block_iv =
            GlProc<GetActiveUniformBlockivFn>("glGetActiveUniformBlockiv");
        const auto get_integer_i_v = GlProc<GetIntegeri_vFn>("glGetIntegeri_v");
        const auto bind_buffer = GlProc<BindBufferFn>("glBindBuffer");
        const auto get_buffer_parameteriv =
            GlProc<GetBufferParameterivFn>("glGetBufferParameteriv");
        const auto get_buffer_sub_data =
            GlProc<GetBufferSubDataFn>("glGetBufferSubData");
        int program = 0;
        get_integer(0x8B8D /* CURRENT_PROGRAM */, &program);
        if (program != 0 && get_block_index && get_block_iv && get_integer_i_v &&
            bind_buffer && get_buffer_parameteriv && get_buffer_sub_data) {
            const unsigned block =
                get_block_index(static_cast<unsigned>(program), "cb0");
            if (block != 0xFFFFFFFFu) {
                int binding = 0;
                get_block_iv(static_cast<unsigned>(program), block,
                             0x8A3F /* UNIFORM_BLOCK_BINDING */, &binding);
                int buffer = 0;
                get_integer_i_v(0x8A28 /* UNIFORM_BUFFER_BINDING */,
                                static_cast<unsigned>(binding), &buffer);
                if (buffer != 0) {
                    int previous = 0;
                    get_integer(0x8A11 /* UNIFORM_BUFFER */, &previous);
                    bind_buffer(0x8A11, static_cast<unsigned>(buffer));
                    int size = 0;
                    get_buffer_parameteriv(0x8A11, 0x8764 /* BUFFER_SIZE */, &size);
                    if (size > 0 && size <= 1024) {
                        std::vector<unsigned char> data(static_cast<size_t>(size));
                        get_buffer_sub_data(0x8A11, 0, size, data.data());
                        const size_t copy = (std::min)(data.size(), size_t{16});
                        std::memcpy(uniform_registers.data(), data.data(), copy);
                        if (data.size() > 16) {
                            std::memcpy(uniform_registers.data() + 16,
                                        data.data() + 16,
                                        (std::min)(data.size() - 16, size_t{16}));
                        }
                        LogLine("uniform block cb0 size=" + std::to_string(size));
                    }
                    bind_buffer(0x8A11, static_cast<unsigned>(previous));
                }
            }
        }
    }
    WriteCaptureBytes("vs_cb0.bin", uniform_registers.data(), 16);
    WriteCaptureBytes("vs_cb1.bin", uniform_registers.data() + 16, 16);
    WriteCaptureBytes("vs_cb2.bin", uniform_registers.data() + 32, 16);
    WriteCaptureBytes("ps_cb0.bin", uniform_registers.data(), 16);

    const unsigned ib_format = type == 0x1405 /* UNSIGNED_INT */ ? 42u : 57u;
    const unsigned index_size = ib_format == 42u ? 4u : 2u;
    const unsigned start_index =
        indices != nullptr
            ? static_cast<unsigned>(reinterpret_cast<uintptr_t>(indices) / index_size)
            : 0u;
    const unsigned topology = mode == 0x0005 /* TRIANGLE_STRIP */ ? 5u : 4u;
    char manifest[2048] = {};
    std::snprintf(
        manifest, sizeof(manifest),
        "api=opengl draw_index=0 type=DrawIndexed index_count=%d start_index=%u "
        "base_vertex=%d vertex_count=0 start_vertex=0 instances=1 start_instance=0 "
        "indirect=0 indirect_bytes=0 stride=%d vb_offset=0 vb_bytes=%u "
        "ib_format=%u ib_offset=%u ib_bytes=%u input_elements=%u "
        "viewport=%d,%d,%dx%d topology=%u rtv_format=%u rtv_width=%d "
        "rtv_height=%d rtv_samples=1 rtv_ok=1 rtv_id=1 rtv_resource_id=1 "
        "rtv_count=%u rtv1_format=%u rtv1_width=%u rtv1_height=%u "
        "rtv1_samples=%u "
        "rtv1_ok=%d blend=%d write_mask=15 src_blend=%u dest_blend=%u blend_op=1 "
        "src_blend_alpha=%u dest_blend_alpha=%u blend_op_alpha=1 "
        "independent_blend=0 blend1=0 write_mask1=15 src_blend1=2 dest_blend1=1 "
        "blend_op1=1 src_blend_alpha1=2 dest_blend_alpha1=1 blend_op_alpha1=1 "
        "blend_factor=1.000,1.000,1.000,1.000 depth=%d depth_write=%d "
        "depth_func=%u dsv_ok=%d depth_format=%u depth_width=%u depth_height=%u "
        "depth_samples=%u depth_read_only=0 depth_mip_slice=0 stencil=%d fill=3 "
        "cull=%u front_ccw=%d depth_bias=%d slope_bias=%.6f bias_clamp=0.000000 "
        "scissor=%d sample_mask=4294967295 texture_ok=%d texture_format=28 "
        "texture_width=%u texture_height=%u texture_mips=1 texture_srv_most=0 "
        "texture_srv_mips=1 sampler_ok=1 sampler_filter=%u address_u=1 "
        "address_v=1 address_w=1 max_aniso=0 min_lod=0.000 max_lod=16.000 "
        "stencil_read=%u stencil_write=%u stencil_ref=%u front_func=%u "
        "front_pass=%u front_fail=%u front_zfail=%u back_func=%u back_pass=%u "
        "back_fail=%u back_zfail=%u "
        "vs=0x%016llx ps=0x%016llx scissor_rect=%d,%d,%d,%d",
        count, start_index, base_vertex, geometry.stride,
        geometry_ok ? static_cast<unsigned>(geometry.vb.size()) : 0u, ib_format,
        start_index, geometry_ok ? static_cast<unsigned>(geometry.ib.size()) : 0u,
        geometry.elements, viewport[0], viewport[1], viewport[2], viewport[3],
        topology, rtv_format_value, width, height,
        has_second_target ? 2u : 1u,
        has_second_target ? rtv_format_value : 0u,
        has_second_target ? static_cast<unsigned>(width) : 0u,
        has_second_target ? static_cast<unsigned>(height) : 0u,
        has_second_target ? 1u : 0u, has_second_target ? 1 : 0,
        blend_enabled, MapBlendFactor(blend_src),
        MapBlendFactor(blend_dst), MapBlendFactor(blend_src_alpha),
        MapBlendFactor(blend_dst_alpha), depth_enabled ? 1 : 0,
        depth_write ? 1 : 0, MapDepthFunc(depth_func),
        has_depth_plane ? 1 : 0, has_depth_plane ? 20u : 0u,
        has_depth_plane ? static_cast<unsigned>(width) : 0u,
        has_depth_plane ? static_cast<unsigned>(height) : 0u,
        has_depth_plane ? 1u : 0u, stencil_test, cull_enabled ? 3u : 1u,
        front_face == 0x0901 ? 1 : 0, static_cast<int>(offset_units),
        static_cast<double>(offset_factor),
        scissor_enabled ? 1 : 0, texture_ok, texture_width, texture_height,
        MapSamplerFilter(min_filter, mag_filter),
        static_cast<unsigned>(stencil_value_mask),
        static_cast<unsigned>(stencil_write_mask),
        static_cast<unsigned>(stencil_ref), MapDepthFunc(stencil_func),
        MapStencilOp(stencil_pass), MapStencilOp(stencil_fail),
        MapStencilOp(stencil_zfail), MapDepthFunc(stencil_func),
        MapStencilOp(stencil_pass), MapStencilOp(stencil_fail),
        MapStencilOp(stencil_zfail),
        static_cast<unsigned long long>(vs_hash),
        static_cast<unsigned long long>(ps_hash), scissor_box[0],
        scissor_box[1], scissor_box[2], scissor_box[3]);
    WriteCaptureBytes("manifest.txt", manifest, std::strlen(manifest));
}

extern "C" void glDrawElements(unsigned int mode, int count, unsigned int type,
                               const void* indices) {
    DrawElementsCapture(mode, count, type, indices, 0, ForwardDrawElements);
}

extern "C" void glDrawElementsBaseVertex(unsigned int mode, int count,
                                        unsigned int type, const void* indices,
                                        int base_vertex) {
    DrawElementsCapture(mode, count, type, indices, base_vertex,
                        ForwardDrawElementsBaseVertex);
}

// The application resolves GL functions through wglGetProcAddress, which the
// real DLL would answer with its own pointers. Return our intercepted entry
// points so draws pass through the shim, and forward everything else.
extern "C" PROC WINAPI VultraWglGetProcAddress(LPCSTR name) {
    if (name != nullptr && std::strcmp(name, "glDrawElements") == 0) {
        return reinterpret_cast<PROC>(&glDrawElements);
    }
    if (name != nullptr && std::strcmp(name, "glDrawElementsBaseVertex") == 0) {
        return reinterpret_cast<PROC>(&glDrawElementsBaseVertex);
    }
    using Fn = PROC(WINAPI*)(LPCSTR);
    static const auto real = RealModule() != nullptr
                                 ? reinterpret_cast<Fn>(GetProcAddress(
                                       RealModule(), "wglGetProcAddress"))
                                 : nullptr;
    return real != nullptr ? real(name) : nullptr;
}
