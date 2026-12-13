// Vultra OpenGL proxy.
//
// The .def file re-exports the complete opengl32 export surface as forwarders
// to `opengl32_real.dll` (a copy of the system DLL staged beside the
// application), so GDI's pixel-format path and the ICD keep working. Only
// glDrawElements is implemented here: it forwards to the real function, logs
// the draw and, when VULTRA_GL_CAPTURE_DIR is set, records the framebuffer
// before and after the first draw. It is staged beside an application as
// opengl32.dll and never installed over the system DLL.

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

void WriteCaptureBytes(const char* name, const void* data, size_t size) {
    char path[MAX_PATH] = {};
    if (!CaptureDirectory(path, MAX_PATH)) return;
    const std::string file = std::string(path) + "\\" + name;
    HANDLE handle = CreateFileA(file.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(handle, data, static_cast<DWORD>(size), &written, nullptr);
    CloseHandle(handle);
}

using ReadPixelsFn = void(WINAPI*)(int, int, int, int, unsigned, unsigned, void*);
using GetIntegervFn = void(WINAPI*)(unsigned, int*);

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
        WriteCaptureBytes("rtv_before.bin", before.data(), before.size());
        WriteCaptureBytes("rtv_after.bin", after.data(), after.size());
        const bool changed = std::memcmp(before.data(), after.data(),
                                         before.size()) != 0;
        char summary[256] = {};
        std::snprintf(summary, sizeof(summary),
                      "capture width=%d height=%d bytes=%zu changed=%d", width,
                      height, before.size(), changed ? 1 : 0);
        LogLine(summary);
        captured = true;
    }
}
