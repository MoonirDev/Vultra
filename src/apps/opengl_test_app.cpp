// Minimal OpenGL test app for the staged proxy.
//
// Loads opengl32.dll by name (so a proxy staged beside the executable is
// picked up), creates a window and a GL context, renders one indexed,
// textured quad with a uniform block, and optionally writes a Vultra capture
// (VULTRA_GL_CAPTURE_DIR) in the same format the feature probe uses.

#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr int kSize = 64;

HMODULE g_opengl = nullptr;

void* GlProc(const char* name) {
    using GetProcFn = PROC(WINAPI*)(LPCSTR);
    static const auto get_proc = reinterpret_cast<GetProcFn>(
        GetProcAddress(g_opengl, "wglGetProcAddress"));
    void* pointer = get_proc != nullptr ? reinterpret_cast<void*>(get_proc(name)) : nullptr;
    if (pointer == nullptr) pointer = reinterpret_cast<void*>(GetProcAddress(g_opengl, name));
    return pointer;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

} // namespace

int main() {
    g_opengl = LoadLibraryW(L"opengl32.dll");
    if (g_opengl == nullptr) {
        std::printf("opengl32.dll could not be loaded\n");
        return 1;
    }
    using WglCreateContextFn = HGLRC(WINAPI*)(HDC);
    using WglMakeCurrentFn = BOOL(WINAPI*)(HDC, HGLRC);
    using WglDeleteContextFn = BOOL(WINAPI*)(HGLRC);
    const auto wgl_create = reinterpret_cast<WglCreateContextFn>(
        GetProcAddress(g_opengl, "wglCreateContext"));
    const auto wgl_make_current = reinterpret_cast<WglMakeCurrentFn>(
        GetProcAddress(g_opengl, "wglMakeCurrent"));
    const auto wgl_delete = reinterpret_cast<WglDeleteContextFn>(
        GetProcAddress(g_opengl, "wglDeleteContext"));
    if (wgl_create == nullptr || wgl_make_current == nullptr || wgl_delete == nullptr) {
        std::printf("wgl entry points are missing\n");
        return 1;
    }

    WNDCLASSW window_class{};
    window_class.lpfnWndProc = WindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"VultraGlApp";
    RegisterClassW(&window_class);
    HWND window = CreateWindowExW(0, window_class.lpszClassName, L"Vultra GL",
                                  WS_OVERLAPPEDWINDOW, 0, 0, 128, 128, nullptr,
                                  nullptr, window_class.hInstance, nullptr);
    if (window == nullptr) return 1;
    HDC dc = GetDC(window);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;
    const int format = ChoosePixelFormat(dc, &pfd);
    if (format == 0 || !SetPixelFormat(dc, format, &pfd)) {
        std::printf("pixel format selection failed\n");
        return 1;
    }
    SetLastError(0);
    HGLRC context = wgl_create(dc);
    if (context == nullptr) {
        std::printf("wglCreateContext failed (GetLastError=%lu)\n",
                    static_cast<unsigned long>(GetLastError()));
        return 1;
    }
    if (!wgl_make_current(dc, context)) {
        std::printf("wglMakeCurrent failed (GetLastError=%lu)\n",
                    static_cast<unsigned long>(GetLastError()));
        return 1;
    }

    using GenFramebuffersFn = void(WINAPI*)(int, unsigned int*);
    using BindFramebufferFn = void(WINAPI*)(unsigned int, unsigned int);
    using FramebufferTexture2DFn = void(WINAPI*)(unsigned int, unsigned int,
                                                 unsigned int, unsigned int, int);
    using CheckFramebufferStatusFn = unsigned int(WINAPI*)(unsigned int);
    using UseProgramFn = void(WINAPI*)(unsigned int);
    using GenTexturesFn = void(WINAPI*)(int, unsigned int*);
    using BindTextureFn = void(WINAPI*)(unsigned int, unsigned int);
    using TexImage2DFn = void(WINAPI*)(unsigned int, int, int, int, int, int,
                                      unsigned int, unsigned int, const void*);
    using ViewportFn = void(WINAPI*)(int, int, int, int);
    using ClearColorFn = void(WINAPI*)(float, float, float, float);
    using ClearFn = void(WINAPI*)(unsigned int);
    using ReadPixelsFn = void(WINAPI*)(int, int, int, int, unsigned int,
                                      unsigned int, void*);
    using GenVertexArraysFn = void(WINAPI*)(int, unsigned int*);
    using BindVertexArrayFn = void(WINAPI*)(unsigned int);
    GenFramebuffersFn gen_framebuffers = nullptr;
    BindFramebufferFn bind_framebuffer = nullptr;
    FramebufferTexture2DFn framebuffer_texture_2d = nullptr;
    CheckFramebufferStatusFn check_framebuffer_status = nullptr;
    UseProgramFn use_program = nullptr;
    GenTexturesFn gen_textures = nullptr;
    BindTextureFn bind_texture = nullptr;
    TexImage2DFn tex_image_2d = nullptr;
    ViewportFn set_viewport = nullptr;
    ClearColorFn clear_color = nullptr;
    ClearFn clear = nullptr;
    ReadPixelsFn read_pixels = nullptr;
    GenVertexArraysFn gen_vertex_arrays = nullptr;
    BindVertexArrayFn bind_vertex_array = nullptr;
    gen_framebuffers = reinterpret_cast<GenFramebuffersFn>(GlProc("glGenFramebuffers"));
    bind_framebuffer = reinterpret_cast<BindFramebufferFn>(GlProc("glBindFramebuffer"));
    framebuffer_texture_2d = reinterpret_cast<FramebufferTexture2DFn>(
        GlProc("glFramebufferTexture2D"));
    check_framebuffer_status = reinterpret_cast<CheckFramebufferStatusFn>(
        GlProc("glCheckFramebufferStatus"));
    use_program = reinterpret_cast<UseProgramFn>(GlProc("glUseProgram"));
    gen_textures = reinterpret_cast<GenTexturesFn>(GlProc("glGenTextures"));
    bind_texture = reinterpret_cast<BindTextureFn>(GlProc("glBindTexture"));
    tex_image_2d = reinterpret_cast<TexImage2DFn>(GlProc("glTexImage2D"));
    set_viewport = reinterpret_cast<ViewportFn>(GlProc("glViewport"));
    clear_color = reinterpret_cast<ClearColorFn>(GlProc("glClearColor"));
    clear = reinterpret_cast<ClearFn>(GlProc("glClear"));
    read_pixels = reinterpret_cast<ReadPixelsFn>(GlProc("glReadPixels"));
    gen_vertex_arrays = reinterpret_cast<GenVertexArraysFn>(GlProc("glGenVertexArrays"));
    bind_vertex_array = reinterpret_cast<BindVertexArrayFn>(GlProc("glBindVertexArray"));

    // Shaders.
    using CreateShaderFn = unsigned int(WINAPI*)(unsigned int);
    using ShaderSourceFn = void(WINAPI*)(unsigned int, int, const char* const*, const int*);
    using CompileShaderFn = void(WINAPI*)(unsigned int);
    using GetShaderivFn = void(WINAPI*)(unsigned int, unsigned int, int*);
    using CreateProgramFn = unsigned int(WINAPI*)();
    using AttachShaderFn = void(WINAPI*)(unsigned int, unsigned int);
    using LinkProgramFn = void(WINAPI*)(unsigned int);
    using GetProgramivFn = void(WINAPI*)(unsigned int, unsigned int, int*);
    const auto create_shader = reinterpret_cast<CreateShaderFn>(GlProc("glCreateShader"));
    const auto shader_source = reinterpret_cast<ShaderSourceFn>(GlProc("glShaderSource"));
    const auto compile_shader = reinterpret_cast<CompileShaderFn>(GlProc("glCompileShader"));
    const auto get_shaderiv = reinterpret_cast<GetShaderivFn>(GlProc("glGetShaderiv"));
    const auto create_program = reinterpret_cast<CreateProgramFn>(GlProc("glCreateProgram"));
    const auto attach_shader = reinterpret_cast<AttachShaderFn>(GlProc("glAttachShader"));
    const auto link_program = reinterpret_cast<LinkProgramFn>(GlProc("glLinkProgram"));
    const auto get_programiv = reinterpret_cast<GetProgramivFn>(GlProc("glGetProgramiv"));
    if (create_shader == nullptr || shader_source == nullptr || compile_shader == nullptr ||
        get_shaderiv == nullptr || create_program == nullptr || attach_shader == nullptr ||
        link_program == nullptr || get_programiv == nullptr) {
        std::printf("shader entry points are missing\n");
        return 1;
    }
    const char* vertex_source =
        "#version 450\n"
        "layout(location = 0) in vec2 position;\n"
        "layout(location = 1) in vec2 texcoord;\n"
        "layout(location = 0) out vec2 vUv;\n"
        "void main() { vUv = texcoord; gl_Position = vec4(position, 0.0, 1.0); }\n";
    const char* fragment_source =
        "#version 450\n"
        "layout(binding = 0, std140) uniform cb0 { vec4 tint; } tintBlock;\n"
        "layout(binding = 0) uniform sampler2D s0;\n"
        "layout(binding = 1) uniform sampler2D s1;\n"
        "layout(binding = 2) uniform sampler2D s2;\n"
        "layout(binding = 3) uniform sampler2D s3;\n"
        "layout(binding = 4) uniform samplerCube s4;\n"
        "layout(binding = 5) uniform sampler2D s5;\n"
        "layout(binding = 6) uniform sampler2D s6;\n"
        "layout(binding = 7) uniform sampler2D s7;\n"
        "layout(location = 0) in vec2 vUv;\n"
        "layout(location = 0) out vec4 color;\n"
        "layout(location = 1) out vec4 color1;\n"
        "void main() { color = tintBlock.tint * (texture(s0, vUv) + texture(s1, vUv) + texture(s2, vUv) + texture(s3, vUv) + texture(s4, vec3(vUv, 1.0)) + texture(s5, vUv) + texture(s6, vUv) + texture(s7, vUv)); color1 = vec4(1.0, 0.0, 0.0, 1.0); }\n";
    const auto compile = [&](unsigned int type, const char* source) -> unsigned int {
        const unsigned int shader = create_shader(type);
        if (shader == 0) return 0;
        shader_source(shader, 1, &source, nullptr);
        compile_shader(shader);
        int status = 0;
        get_shaderiv(shader, 0x8B81, &status);
        return status != 0 ? shader : 0;
    };
    const unsigned int vertex_shader = compile(0x8B31, vertex_source);
    const unsigned int fragment_shader = compile(0x8B30, fragment_source);
    if (vertex_shader == 0 || fragment_shader == 0) {
        std::printf("shader compilation failed\n");
        return 1;
    }
    const unsigned int program = create_program();
    attach_shader(program, vertex_shader);
    attach_shader(program, fragment_shader);
    link_program(program);
    int linked = 0;
    get_programiv(program, 0x8B82, &linked);
    if (linked == 0) {
        std::printf("program link failed\n");
        return 1;
    }

    // Offscreen target.
    unsigned int fbo = 0;
    unsigned int color_texture = 0;
    gen_textures(1, &color_texture);
    char srgb_text[8] = {};
    const bool srgb_target =
        GetEnvironmentVariableA("VULTRA_GL_SRGB", srgb_text, 8) > 0 &&
        srgb_text[0] == '1';
    const unsigned color_internal_format =
        srgb_target ? 0x8C43 /* SRGB8_ALPHA8 */ : 0x8058 /* RGBA8 */;
    bind_texture(0x0DE1, color_texture);
    tex_image_2d(0x0DE1, 0, color_internal_format, kSize, kSize, 0, 0x1908,
                 0x1401, nullptr);
    // Second texture unit so the capture and translation cover more than s0.
    using ActiveTextureFn = void(WINAPI*)(unsigned);
    using TextureParameterFn = void(WINAPI*)(unsigned, unsigned, int);
    const auto active_texture = reinterpret_cast<ActiveTextureFn>(
        GlProc("glActiveTexture"));
    // GL 1.1 core export, not a wgl extension function.
    const auto texture_parameter = reinterpret_cast<TextureParameterFn>(
        GetProcAddress(g_opengl, "glTexParameteri"));
    if (active_texture != nullptr && texture_parameter != nullptr) {
        active_texture(0x84C1 /* TEXTURE1 */);
        unsigned int second_texture = 0;
        gen_textures(1, &second_texture);
        bind_texture(0x0DE1, second_texture);
        const unsigned char second_texel[4] = {64, 128, 255, 255};
        tex_image_2d(0x0DE1, 0, 0x8058, 1, 1, 0, 0x1908, 0x1401, second_texel);
        active_texture(0x84C2 /* TEXTURE2 */);
        unsigned int third_texture = 0;
        gen_textures(1, &third_texture);
        bind_texture(0x0DE1, third_texture);
        // 2x2 with distinct texels plus linear filtering and clamp addressing,
        // so the captured sampler state changes the result.
        const unsigned char third_texels[4][4] = {{255, 0, 0, 255},
                                                  {0, 255, 0, 255},
                                                  {0, 0, 255, 255},
                                                  {255, 255, 0, 255}};
        tex_image_2d(0x0DE1, 0, 0x8058, 2, 2, 0, 0x1908, 0x1401,
                     third_texels);
        // A second mip level so the captured chain is a real mip chain.
        const unsigned char third_mip[4] = {128, 128, 128, 255};
        tex_image_2d(0x0DE1, 1, 0x8058, 1, 1, 0, 0x1908, 0x1401, third_mip);
        const bool nearest_sampling =
            GetEnvironmentVariableA("VULTRA_GL_NEAREST", nullptr, 0) > 0;
        texture_parameter(0x0DE1, 0x2801,
                          nearest_sampling ? 0x2700 : 0x2601 /* MIN */);
        texture_parameter(0x0DE1, 0x2800,
                          nearest_sampling ? 0x2600 : 0x2601 /* MAG */);
        texture_parameter(0x0DE1, 0x2802, 0x812F /* WRAP_S CLAMP_TO_EDGE */);
        texture_parameter(0x0DE1, 0x2803, 0x812F /* WRAP_T CLAMP_TO_EDGE */);

        active_texture(0x84C3 /* TEXTURE3 */);
        unsigned int fourth_texture = 0;
        gen_textures(1, &fourth_texture);
        bind_texture(0x0DE1, fourth_texture);
        // 256x256 with four mips, each a distinct color, so the selected mip
        // is visible in the output: the 64-pixel quad gives LOD ~ 2.
        {
            const int level_sizes[4] = {256, 128, 64, 32};
            const unsigned char level_colors[4][4] = {
                {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255},
                {255, 255, 255, 255}};
            for (int level = 0; level < 4; ++level) {
                const size_t texels = static_cast<size_t>(level_sizes[level]) *
                                      level_sizes[level];
                std::vector<unsigned char> pixels(texels * 4);
                for (size_t texel = 0; texel < texels; ++texel) {
                    std::memcpy(pixels.data() + texel * 4, level_colors[level], 4);
                }
                tex_image_2d(0x0DE1, level, 0x8058, level_sizes[level],
                             level_sizes[level], 0, 0x1908, 0x1401,
                             pixels.data());
            }
            texture_parameter(0x0DE1, 0x2801, 0x2700 /* NEAREST_MIPMAP_NEAREST */);
            texture_parameter(0x0DE1, 0x2800, 0x2600 /* NEAREST */);
        }
        active_texture(0x84C4 /* TEXTURE4 */);
        unsigned int cube_texture = 0;
        gen_textures(1, &cube_texture);
        bind_texture(0x8513 /* TEXTURE_CUBE_MAP */, cube_texture);
        for (unsigned face = 0; face < 6; ++face) {
            unsigned char face_texels[2 * 2 * 4];
            for (int texel = 0; texel < 4; ++texel) {
                face_texels[texel * 4 + 0] = static_cast<unsigned char>(face * 40);
                face_texels[texel * 4 + 1] =
                    static_cast<unsigned char>(255 - face * 40);
                face_texels[texel * 4 + 2] = 128;
                face_texels[texel * 4 + 3] = 255;
            }
            tex_image_2d(0x8515 /* CUBE_MAP_POSITIVE_X */ + face, 0, 0x8058, 2, 2,
                         0, 0x1908, 0x1401, face_texels);
        }
        texture_parameter(0x8513, 0x2801, 0x2600 /* NEAREST */);
        texture_parameter(0x8513, 0x2800, 0x2600 /* NEAREST */);
        active_texture(0x84C5 /* TEXTURE5 */);
        unsigned int fifth_texture = 0;
        gen_textures(1, &fifth_texture);
        bind_texture(0x0DE1, fifth_texture);
        const unsigned char fifth_texel[4] = {255, 0, 255, 255};
        tex_image_2d(0x0DE1, 0, 0x8058, 1, 1, 0, 0x1908, 0x1401, fifth_texel);
        for (unsigned unit = 6; unit <= 7; ++unit) {
            active_texture(0x84C0 + unit);
            unsigned int extra_texture = 0;
            gen_textures(1, &extra_texture);
            bind_texture(0x0DE1, extra_texture);
            const unsigned char extra_texel[4] = {
                static_cast<unsigned char>(unit * 30), 40,
                static_cast<unsigned char>(255 - unit * 20), 255};
            tex_image_2d(0x0DE1, 0, 0x8058, 1, 1, 0, 0x1908, 0x1401,
                         extra_texel);
        }
        active_texture(0x84C0 /* TEXTURE0 */);
    }
    gen_framebuffers(1, &fbo);
    bind_framebuffer(0x8D40, fbo);
    framebuffer_texture_2d(0x8D40, 0x8CE0, 0x0DE1, color_texture, 0);
    // Second render target for the MRT path.
    unsigned int color_texture1 = 0;
    gen_textures(1, &color_texture1);
    bind_texture(0x0DE1, color_texture1);
    tex_image_2d(0x0DE1, 0, color_internal_format, kSize, kSize, 0, 0x1908,
                 0x1401, nullptr);
    framebuffer_texture_2d(0x8D40, 0x8CE1 /* COLOR_ATTACHMENT1 */, 0x0DE1,
                          color_texture1, 0);
    {
        // Without draw buffers for both attachments the second output is
        // discarded.
        using DrawBuffersFn = void(WINAPI*)(int, const unsigned*);
        const auto draw_buffers = reinterpret_cast<DrawBuffersFn>(
            GlProc("glDrawBuffers"));
        const unsigned attachments[2] = {0x8CE0 /* COLOR_ATTACHMENT0 */,
                                         0x8CE1 /* COLOR_ATTACHMENT1 */};
        if (draw_buffers != nullptr) draw_buffers(2, attachments);
    }
    // Depth-stencil attachment so the depth test path is exercised too.
    unsigned int depth_texture = 0;
    gen_textures(1, &depth_texture);
    bind_texture(0x0DE1, depth_texture);
    tex_image_2d(0x0DE1, 0, 0x88F0 /* DEPTH24_STENCIL8 */, kSize, kSize, 0,
                 0x84F9 /* DEPTH_STENCIL */, 0x84FA /* UINT_24_8 */, nullptr);
    framebuffer_texture_2d(0x8D40, 0x821A /* DEPTH_STENCIL_ATTACHMENT */,
                          0x0DE1, depth_texture, 0);

    // Geometry and the sampler texture.
    using GenBuffersFn = void(WINAPI*)(int, unsigned int*);
    using BindBufferFn = void(WINAPI*)(unsigned int, unsigned int);
    using BufferDataFn = void(WINAPI*)(unsigned int, ptrdiff_t, const void*, unsigned int);
    using EnableVertexAttribArrayFn = void(WINAPI*)(unsigned int);
    using VertexAttribPointerFn = void(WINAPI*)(unsigned int, int, unsigned int,
                                               unsigned char, int, const void*);
    using DrawElementsFn = void(WINAPI*)(unsigned int, int, unsigned int, const void*);
    const auto gen_buffers = reinterpret_cast<GenBuffersFn>(GlProc("glGenBuffers"));
    const auto bind_buffer = reinterpret_cast<BindBufferFn>(GlProc("glBindBuffer"));
    const auto buffer_data = reinterpret_cast<BufferDataFn>(GlProc("glBufferData"));
    const auto enable_attrib = reinterpret_cast<EnableVertexAttribArrayFn>(
        GlProc("glEnableVertexAttribArray"));
    const auto attrib_pointer = reinterpret_cast<VertexAttribPointerFn>(
        GlProc("glVertexAttribPointer"));
    const auto draw_elements = reinterpret_cast<DrawElementsFn>(GlProc("glDrawElements"));
    if (gen_buffers == nullptr || bind_buffer == nullptr || buffer_data == nullptr ||
        enable_attrib == nullptr || attrib_pointer == nullptr ||
        draw_elements == nullptr || gen_vertex_arrays == nullptr ||
        bind_vertex_array == nullptr) {
        std::printf("buffer entry points are missing\n");
        return 1;
    }
    unsigned int vao = 0;
    unsigned int vbo = 0;
    unsigned int ibo = 0;
    unsigned int sampler_texture = 0;
    gen_vertex_arrays(1, &vao);
    bind_vertex_array(vao);
    const float vertices[4][4] = {{-1.0f, -1.0f, 0.0f, 0.0f},
                                 {1.0f, -1.0f, 1.0f, 0.0f},
                                 {-1.0f, 1.0f, 0.0f, 1.0f},
                                 {1.0f, 1.0f, 1.0f, 1.0f}};
    gen_buffers(1, &vbo);
    bind_buffer(0x8892, vbo);
    buffer_data(0x8892, sizeof(vertices), vertices, 0x88E4);
    enable_attrib(0);
    attrib_pointer(0, 2, 0x1406, 0, 16, nullptr);
    enable_attrib(1);
    attrib_pointer(1, 2, 0x1406, 0, 16,
                   reinterpret_cast<const void*>(static_cast<uintptr_t>(8)));
    const unsigned short indices[6] = {0, 1, 2, 2, 1, 3};
    gen_buffers(1, &ibo);
    bind_buffer(0x8893, ibo);
    buffer_data(0x8893, sizeof(indices), indices, 0x88E4);
    gen_textures(1, &sampler_texture);
    bind_texture(0x0DE1, sampler_texture);
    const unsigned char white_texel[4] = {255, 255, 255, 255};
    tex_image_2d(0x0DE1, 0, 0x8058, 1, 1, 0, 0x1908, 0x1401, white_texel);

    // Uniform block with the tint.
    using BindBufferBaseFn = void(WINAPI*)(unsigned int, unsigned int, unsigned int);
    const auto bind_buffer_base = reinterpret_cast<BindBufferBaseFn>(
        GlProc("glBindBufferBase"));
    const float tint[4] = {0.25f, 0.4f, 0.75f, 1.0f};
    unsigned int ubo = 0;
    gen_buffers(1, &ubo);
    bind_buffer(0x8A11, ubo);
    buffer_data(0x8A11, sizeof(tint), tint, 0x88E4);
    if (bind_buffer_base != nullptr) bind_buffer_base(0x8A11, 0, ubo);

    // Alpha blending so the captured blend state is exercised.
    using EnableFn = void(WINAPI*)(unsigned);
    using BlendFuncFn = void(WINAPI*)(unsigned, unsigned);
    const auto gl_enable = reinterpret_cast<EnableFn>(
        GetProcAddress(g_opengl, "glEnable"));
    const auto blend_func = reinterpret_cast<BlendFuncFn>(
        GetProcAddress(g_opengl, "glBlendFunc"));
    if (srgb_target && gl_enable != nullptr) {
        char framebuffer_srgb[8] = {};
        if (GetEnvironmentVariableA("VULTRA_GL_FRAMEBUFFER_SRGB", framebuffer_srgb,
                                    8) > 0 &&
            framebuffer_srgb[0] == '1') {
            gl_enable(0x8DB9 /* FRAMEBUFFER_SRGB */);
        }
    }
    if (gl_enable != nullptr && blend_func != nullptr) {
        gl_enable(0x0BE2 /* BLEND */);
        gl_enable(0x0B90 /* STENCIL_TEST */);
        using StencilFuncFn = void(WINAPI*)(unsigned, int, unsigned);
        using StencilOpFn = void(WINAPI*)(unsigned, unsigned, unsigned);
        const auto stencil_func = reinterpret_cast<StencilFuncFn>(
            GetProcAddress(g_opengl, "glStencilFunc"));
        const auto stencil_op = reinterpret_cast<StencilOpFn>(
            GetProcAddress(g_opengl, "glStencilOp"));
        if (stencil_func != nullptr) stencil_func(0x0207 /* ALWAYS */, 0, 0xFF);
        if (stencil_op != nullptr) stencil_op(0x1E00 /* KEEP */, 0x1E00, 0x1E00);
        blend_func(0x0302 /* SRC_ALPHA */, 0x0303 /* ONE_MINUS_SRC_ALPHA */);
    }
    if (gl_enable != nullptr) {
        gl_enable(0x0B71 /* DEPTH_TEST */);
        using DepthFuncFn = void(WINAPI*)(unsigned);
        const auto depth_func = reinterpret_cast<DepthFuncFn>(
            GetProcAddress(g_opengl, "glDepthFunc"));
        if (depth_func != nullptr) depth_func(0x0201 /* LESS */);
    }
    set_viewport(0, 0, kSize, kSize);
    clear_color(0.0f, 0.0f, 0.0f, 1.0f);
    clear(0x4000 | 0x0100 /* COLOR | DEPTH */);
    std::vector<unsigned char> before(kSize * kSize * 4);
    read_pixels(0, 0, kSize, kSize, 0x1908, 0x1401, before.data());
    use_program(program);
    draw_elements(0x0004, 6, 0x1403, nullptr);
    std::vector<unsigned char> after(kSize * kSize * 4);
    read_pixels(0, 0, kSize, kSize, 0x1908, 0x1401, after.data());

    // Second draw into a smaller viewport, after the first draw's reference
    // readback, so VULTRA_GL_CAPTURE_INDEX=2 has a distinct draw to select.
    set_viewport(kSize / 4, kSize / 4, kSize / 2, kSize / 2);
    // A 32-bit index buffer and a triangle strip exercise the remaining
    // index/topology variants.
    unsigned int ibo32 = 0;
    gen_buffers(1, &ibo32);
    bind_buffer(0x8893 /* ELEMENT_ARRAY_BUFFER */, ibo32);
    const unsigned int indices32[4] = {0, 1, 2, 3};
    buffer_data(0x8893, sizeof(indices32), indices32, 0x88E4);
    bind_buffer(0x8893 /* ELEMENT_ARRAY_BUFFER */, ibo);
    using DrawBaseVertexFn = void(WINAPI*)(unsigned, int, unsigned,
                                          const void*, int);
    const auto draw_base_vertex = reinterpret_cast<DrawBaseVertexFn>(
        GlProc("glDrawElementsBaseVertex"));
    if (draw_base_vertex != nullptr) {
        // base_vertex 1 shifts the triangle to vertices 1,2,3.
        draw_base_vertex(0x0004 /* TRIANGLES */, 3, 0x1403 /* UNSIGNED_SHORT */,
                         nullptr, 1);
    } else {
        draw_elements(0x0004, 3, 0x1403, nullptr);
    }
    std::printf("draw2=0x%08lx\n", static_cast<unsigned long>(0));

    char capture_text[MAX_PATH] = {};
    const DWORD capture_length =
        GetEnvironmentVariableA("VULTRA_GL_CAPTURE_DIR", capture_text, MAX_PATH);
    char app_capture_text[8] = {};
    const bool app_capture_enabled =
        GetEnvironmentVariableA("VULTRA_GL_APP_CAPTURE", app_capture_text, 8) == 0 ||
        app_capture_text[0] != '0';
    if (app_capture_enabled && capture_length > 0 && capture_length < MAX_PATH) {
        const std::filesystem::path root(capture_text);
        std::error_code ec;
        std::filesystem::create_directories(root / "shaders", ec);
        const auto write_bytes = [](const std::filesystem::path& path,
                                    const void* data, size_t size) {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            out.write(static_cast<const char*>(data),
                      static_cast<std::streamsize>(size));
            return out.good();
        };
        const std::string vs_text(vertex_source);
        const std::string ps_text(fragment_source);
        const auto fnv = [](const std::string& text) {
            uint64_t hash = 0xcbf29ce484222325ull;
            for (const char ch : text) {
                hash ^= static_cast<unsigned char>(ch);
                hash *= 0x100000001b3ull;
            }
            return hash;
        };
        const uint64_t vs_hash = fnv(vs_text);
        const uint64_t ps_hash = fnv(ps_text);
        char manifest[2048] = {};
        std::snprintf(
            manifest, sizeof(manifest),
            "api=opengl draw_index=0 type=DrawIndexed index_count=6 "
            "start_index=0 base_vertex=0 vertex_count=4 start_vertex=0 "
            "instances=1 start_instance=0 indirect=0 indirect_bytes=0 stride=16 "
            "vb_offset=0 vb_bytes=64 ib_format=57 ib_offset=0 ib_bytes=12 "
            "input_elements=2 viewport=0,0,64x64 topology=4 rtv_format=28 "
            "rtv_width=64 rtv_height=64 rtv_samples=1 rtv_ok=1 rtv_id=1 "
            "rtv_resource_id=1 rtv_count=1 rtv1_format=0 rtv1_width=0 "
            "rtv1_height=0 rtv1_samples=0 rtv1_ok=0 blend=0 write_mask=15 "
            "src_blend=2 dest_blend=1 blend_op=1 src_blend_alpha=2 "
            "dest_blend_alpha=1 blend_op_alpha=1 independent_blend=0 blend1=0 "
            "write_mask1=15 src_blend1=2 dest_blend1=1 blend_op1=1 "
            "blend_factor=1.000,1.000,1.000,1.000 depth=0 depth_write=0 "
            "depth_func=8 fill=3 cull=1 front_ccw=1 depth_bias=0 "
            "slope_bias=0.000000 bias_clamp=0.000000 scissor=0 "
            "sample_mask=4294967295 texture_ok=1 texture_format=28 "
            "texture_width=1 texture_height=1 texture_mips=1 "
            "texture_srv_most=0 texture_srv_mips=1 sampler_ok=1 "
            "sampler_filter=0 address_u=1 address_v=1 address_w=1 max_aniso=0 "
            "min_lod=0.000 max_lod=16.000 vs=0x%016llx ps=0x%016llx "
            "scissor_rect=0,0,64,64\n",
            static_cast<unsigned long long>(vs_hash),
            static_cast<unsigned long long>(ps_hash));
        const char* layout =
            "semantic=POSITION semantic_index=0 format=16 slot=0 offset=0 "
            "classification=0 step=0\n"
            "semantic=TEXCOORD semantic_index=0 format=16 slot=0 offset=8 "
            "classification=0 step=0\n";
        const std::vector<uint8_t> white(4, 255);
        const std::vector<uint8_t> zero_cb(16, 0);
        const char* texture_slots =
            "slot=0 ok=1 format=28 width=1 height=1 mips=1 srv_most=0 "
            "srv_mips=1 dim=4 array=1 samples=1 file=texture_slot0.bin "
            "chain=texture_slot0_chain.bin\n";
        char shader_manifest[256] = {};
        std::snprintf(shader_manifest, sizeof(shader_manifest),
                      "stage=vs file=shader_0_vs.glsl size=%u hash=0x%016llx\n"
                      "stage=ps file=shader_1_ps.glsl size=%u hash=0x%016llx\n",
                      static_cast<unsigned>(vs_text.size()),
                      static_cast<unsigned long long>(vs_hash),
                      static_cast<unsigned>(ps_text.size()),
                      static_cast<unsigned long long>(ps_hash));
        const bool written =
            write_bytes(root / "manifest.txt", manifest, std::strlen(manifest)) &&
            write_bytes(root / "input_layout.txt", layout, std::strlen(layout)) &&
            write_bytes(root / "vb.bin", vertices, sizeof(vertices)) &&
            write_bytes(root / "ib.bin", indices, sizeof(indices)) &&
            write_bytes(root / "rtv_before.bin", before.data(), before.size()) &&
            write_bytes(root / "rtv_after.bin", after.data(), after.size()) &&
            write_bytes(root / "texture.bin", white.data(), white.size()) &&
            write_bytes(root / "texture_slot0.bin", white.data(), white.size()) &&
            write_bytes(root / "texture_chain.bin", white.data(), white.size()) &&
            write_bytes(root / "texture_slot0_chain.bin", white.data(), white.size()) &&
            write_bytes(root / "texture_slots.txt", texture_slots,
                        std::strlen(texture_slots)) &&
            write_bytes(root / "vs_cb0.bin", zero_cb.data(), zero_cb.size()) &&
            write_bytes(root / "vs_cb1.bin", zero_cb.data(), zero_cb.size()) &&
            write_bytes(root / "vs_cb2.bin", zero_cb.data(), zero_cb.size()) &&
            write_bytes(root / "ps_cb0.bin", tint, sizeof(tint)) &&
            write_bytes(root / "shaders" / "manifest.txt", shader_manifest,
                        std::strlen(shader_manifest)) &&
            write_bytes(root / "shaders" / "shader_0_vs.glsl", vs_text.data(),
                        vs_text.size()) &&
            write_bytes(root / "shaders" / "shader_1_ps.glsl", ps_text.data(),
                        ps_text.size());
        std::printf("capture=%s\n", written ? "written" : "failed");
    }

    std::printf("center=%u,%u,%u,%u\n",
                after[(32 * kSize + 32) * 4 + 0], after[(32 * kSize + 32) * 4 + 1],
                after[(32 * kSize + 32) * 4 + 2], after[(32 * kSize + 32) * 4 + 3]);
    wgl_make_current(nullptr, nullptr);
    wgl_delete(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    return 0;
}
