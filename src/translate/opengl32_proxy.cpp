// Vultra OpenGL proxy.
//
// The .def file re-exports the complete opengl32 export surface as forwarders
// to `opengl32_real.dll` (a copy of the system DLL staged beside the
// application), so GDI's pixel-format path and the ICD keep working. Only
// glDrawElements is implemented here: it forwards to the real function, logs
// the draw and, when VULTRA_GL_CAPTURE_DIR is set, records the framebuffer
// around the first draw plus the bound program's GLSL sources. It is staged
// beside an application as opengl32.dll and never installed over the system
// DLL.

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
using GetBufferParameterivFn = void(WINAPI*)(unsigned, unsigned, int*);
using GetBufferSubDataFn = void(WINAPI*)(unsigned, int, int, void*);
using GetVertexAttribivFn = void(WINAPI*)(unsigned, unsigned, int*);
using GetVertexAttribPointervFn = void(WINAPI*)(unsigned, unsigned, void**);

// Captures the bound vertex/index buffers and the enabled attribute layout.
// Returns false when the buffers cannot be read.
bool CaptureGeometry(void* real_wgl, std::string* layout_text) {
    using WglGetProcAddressFn = PROC(WINAPI*)(LPCSTR);
    const auto real_wgl_address =
        reinterpret_cast<WglGetProcAddressFn>(real_wgl);
    if (real_wgl_address == nullptr) return false;
    const auto get_buffer_parameteriv =
        reinterpret_cast<GetBufferParameterivFn>(
            real_wgl_address("glGetBufferParameteriv"));
    const auto get_buffer_sub_data = reinterpret_cast<GetBufferSubDataFn>(
        real_wgl_address("glGetBufferSubData"));
    const auto get_attrib_iv =
        reinterpret_cast<GetVertexAttribivFn>(real_wgl_address("glGetVertexAttribiv"));
    const auto get_attrib_pointer = reinterpret_cast<GetVertexAttribPointervFn>(
        real_wgl_address("glGetVertexAttribPointerv"));
    const auto get_integer = reinterpret_cast<GetIntegervFn>(
        GetProcAddress(RealModule(), "glGetIntegerv"));
    if (!get_buffer_parameteriv || !get_buffer_sub_data || !get_attrib_iv ||
        !get_attrib_pointer || !get_integer) {
        return false;
    }
    int array_buffer = 0;
    int element_buffer = 0;
    get_integer(0x8894 /* ARRAY_BUFFER_BINDING */, &array_buffer);
    get_integer(0x8895 /* ELEMENT_ARRAY_BUFFER_BINDING */, &element_buffer);
    if (array_buffer == 0 || element_buffer == 0) return false;
    int vb_size = 0;
    int ib_size = 0;
    get_buffer_parameteriv(0x8892 /* ARRAY_BUFFER */, 0x8764 /* BUFFER_SIZE */, &vb_size);
    get_buffer_parameteriv(0x8893 /* ELEMENT_ARRAY_BUFFER */, 0x8764, &ib_size);
    if (vb_size <= 0 || ib_size <= 0 || vb_size > 16 * 1024 * 1024 ||
        ib_size > 16 * 1024 * 1024) {
        return false;
    }
    std::vector<unsigned char> vb(static_cast<size_t>(vb_size));
    std::vector<unsigned char> ib(static_cast<size_t>(ib_size));
    get_buffer_sub_data(0x8892, 0, vb_size, vb.data());
    get_buffer_sub_data(0x8893, 0, ib_size, ib.data());
    WriteCaptureBytes("shim\\vb.bin", vb.data(), vb.size());
    WriteCaptureBytes("shim\\ib.bin", ib.data(), ib.size());
    const auto format_for = [](int type, int size) -> int {
        if (type == 0x1406 /* FLOAT */) {
            if (size == 1) return 41;
            if (size == 2) return 16;
            if (size == 3) return 6;
            if (size == 4) return 2;
        }
        return 0;
    };
    layout_text->clear();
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
        *layout_text += "semantic=ATTRIB semantic_index=" + std::to_string(location) +
                        " format=" + std::to_string(format) + " slot=0 offset=" +
                        std::to_string(reinterpret_cast<uintptr_t>(pointer)) +
                        " classification=0 step=0\n";
    }
    return !layout_text->empty();
}

using ReadPixelsFn = void(WINAPI*)(int, int, int, int, unsigned, unsigned, void*);
using GetProgramivFn = void(WINAPI*)(unsigned, unsigned, int*);
using GetAttachedShadersFn = void(WINAPI*)(unsigned, unsigned, int*, unsigned*);
using GetShaderivFn = void(WINAPI*)(unsigned, unsigned, int*);
using GetShaderSourceFn = void(WINAPI*)(unsigned, int, int*, char*);

// Writes the bound program's GLSL sources as shaders/manifest.txt plus
// shader_<n>_<stage>.glsl. OpenGL has no DXBC container, so the sources are
// stored as text (same as the probe capture).
void CaptureShaders(HMODULE real) {
    if (real == nullptr) return;
    const auto get_integer =
        reinterpret_cast<GetIntegervFn>(GetProcAddress(real, "glGetIntegerv"));
    // GL 2.0 entry points are not exports of opengl32.dll; the real
    // wglGetProcAddress resolves them.
    using WglGetProcAddressFn = PROC(WINAPI*)(LPCSTR);
    const auto real_wgl = reinterpret_cast<WglGetProcAddressFn>(
        GetProcAddress(real, "wglGetProcAddress"));
    const auto resolve = [real_wgl](const char* name) -> PROC {
        return real_wgl != nullptr ? real_wgl(name) : nullptr;
    };
    const auto get_programiv =
        reinterpret_cast<GetProgramivFn>(resolve("glGetProgramiv"));
    const auto get_attached =
        reinterpret_cast<GetAttachedShadersFn>(resolve("glGetAttachedShaders"));
    const auto get_shaderiv =
        reinterpret_cast<GetShaderivFn>(resolve("glGetShaderiv"));
    const auto get_shader_source =
        reinterpret_cast<GetShaderSourceFn>(resolve("glGetShaderSource"));
    if (!get_integer || !get_programiv || !get_attached || !get_shaderiv ||
        !get_shader_source) {
        return;
    }
    int program = 0;
    get_integer(0x8B8D /* GL_CURRENT_PROGRAM */, &program);
    if (program == 0) return;
    int attached = 0;
    get_programiv(static_cast<unsigned>(program), 0x8B86 /* ATTACHED_SHADERS */,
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
        get_shaderiv(shaders[i], 0x8B4F /* GL_SHADER_TYPE */, &type);
        const char* stage = type == 0x8B31 /* VERTEX_SHADER */
                                ? "vs"
                                : (type == 0x8B30 /* FRAGMENT_SHADER */ ? "ps"
                                                                      : nullptr);
        if (stage == nullptr) continue;
        int length = 0;
        get_shaderiv(shaders[i], 0x8B88 /* GL_SHADER_SOURCE_LENGTH */, &length);
        if (length <= 0 || length > 64 * 1024) continue;
        std::vector<char> source(static_cast<size_t>(length) + 1, 0);
        int written = 0;
        get_shader_source(shaders[i], length, &written, source.data());
        const std::string text(source.data(),
                               written > 0 ? static_cast<size_t>(written) : 0);
        char name[64] = {};
        std::snprintf(name, sizeof(name), "shim\\shaders\\shader_%d_%s.glsl", index, stage);
        WriteCaptureBytes(name, text.data(), text.size());
        char line[256] = {};
        std::snprintf(line, sizeof(line),
                      "stage=%s file=shader_%d_%s.glsl size=%u hash=0x%016llx\n",
                      stage, index, stage, static_cast<unsigned>(text.size()),
                      static_cast<unsigned long long>(Fnv1a(text)));
        manifest += line;
        ++index;
    }
    if (!manifest.empty()) {
        WriteCaptureBytes("shim\\shaders\\manifest.txt", manifest.data(),
                          manifest.size());
    }
}

} // namespace

extern "C" void glDrawElements(unsigned int mode, int count, unsigned int type,
                               const void* indices) {
    using Fn = void(WINAPI*)(unsigned int, int, unsigned int, const void*);
    static const auto fn = RealModule() != nullptr
                               ? reinterpret_cast<Fn>(
                                     GetProcAddress(RealModule(), "glDrawElements"))
                               : nullptr;
    static bool captured = false;
    char line[256] = {};
    std::snprintf(line, sizeof(line),
                  "draw_elements mode=%u count=%d type=%u indices=%p", mode,
                  count, type, indices);
    LogLine(line);

    // Record the framebuffer around the first draw when a capture directory is
    // set. The pixels are the same bottom-up RGBA8 readback the probe uses.
    char capture_path[MAX_PATH] = {};
    const bool capture =
        !captured && CaptureDirectory(capture_path, MAX_PATH);
    int width = 0;
    int height = 0;
    std::vector<unsigned char> before;
    ReadPixelsFn read_pixels = nullptr;
    if (capture) {
        read_pixels = reinterpret_cast<ReadPixelsFn>(
            GetProcAddress(RealModule(), "glReadPixels"));
        const auto get_integer = reinterpret_cast<GetIntegervFn>(
            GetProcAddress(RealModule(), "glGetIntegerv"));
        if (read_pixels != nullptr && get_integer != nullptr) {
            int viewport[4] = {};
            get_integer(0x0BA2 /* GL_VIEWPORT */, viewport);
            width = viewport[2];
            height = viewport[3];
            if (width > 0 && height > 0 && width <= 4096 && height <= 4096) {
                before.resize(static_cast<size_t>(width) * height * 4);
                read_pixels(0, 0, width, height, 0x1908 /* RGBA */,
                            0x1401 /* UNSIGNED_BYTE */, before.data());
            }
        }
    }

    if (fn != nullptr) fn(mode, count, type, indices);

    if (!before.empty() && read_pixels != nullptr) {
        std::vector<unsigned char> after(before.size());
        read_pixels(0, 0, width, height, 0x1908, 0x1401, after.data());
        WriteCaptureBytes("shim\\rtv_before.bin", before.data(), before.size());
        WriteCaptureBytes("shim\\rtv_after.bin", after.data(), after.size());
        const bool changed = std::memcmp(before.data(), after.data(),
                                         before.size()) != 0;
        char summary[256] = {};
        std::snprintf(summary, sizeof(summary),
                      "capture width=%d height=%d bytes=%zu changed=%d", width,
                      height, before.size(), changed ? 1 : 0);
        LogLine(summary);
        captured = true;
        CaptureShaders(RealModule());
        std::string layout_text;
        if (CaptureGeometry(
                reinterpret_cast<void*>(GetProcAddress(RealModule(),
                                                      "wglGetProcAddress")),
                &layout_text)) {
            WriteCaptureBytes("shim\\input_layout.txt", layout_text.data(),
                              layout_text.size());
            LogLine("geometry captured: " + std::to_string(layout_text.size()) +
                    " layout bytes");
        } else {
            LogLine("geometry capture failed");
        }
    }
}

// The application resolves GL functions through wglGetProcAddress, which the
// real DLL would answer with its own pointers. Return our intercepted entry
// points so draws pass through the shim, and forward everything else.
extern "C" PROC WINAPI VultraWglGetProcAddress(LPCSTR name) {
    if (name != nullptr && std::strcmp(name, "glDrawElements") == 0) {
        return reinterpret_cast<PROC>(&glDrawElements);
    }
    using Fn = PROC(WINAPI*)(LPCSTR);
    static const auto real = RealModule() != nullptr
                                 ? reinterpret_cast<Fn>(GetProcAddress(
                                       RealModule(), "wglGetProcAddress"))
                                 : nullptr;
    return real != nullptr ? real(name) : nullptr;
}
