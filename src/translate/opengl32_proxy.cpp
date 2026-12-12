// Vultra OpenGL proxy.
//
// The .def file re-exports the complete opengl32 export surface as forwarders
// to `opengl32_real.dll` (a copy of the system DLL staged beside the
// application), so GDI's pixel-format path and the ICD keep working. Only
// glDrawElements is implemented here: it forwards to the real function and
// logs the draw. It is staged beside an application as opengl32.dll and never
// installed over the system DLL.

#include <windows.h>

#include <cstdio>
#include <string>

namespace {

HMODULE RealModule() {
    static HMODULE module = LoadLibraryW(L"opengl32_real.dll");
    return module;
}

void LogLine(const std::string& line) {
    char path[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableA("VULTRA_GL_CAPTURE_DIR", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return;
    CreateDirectoryA(path, nullptr);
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

} // namespace

extern "C" void glDrawElements(unsigned int mode, int count, unsigned int type,
                               const void* indices) {
    using Fn = void(WINAPI*)(unsigned int, int, unsigned int, const void*);
    static const auto fn = RealModule() != nullptr
                               ? reinterpret_cast<Fn>(
                                     GetProcAddress(RealModule(), "glDrawElements"))
                               : nullptr;
    char line[256] = {};
    std::snprintf(line, sizeof(line),
                  "draw_elements mode=%u count=%d type=%u indices=%p", mode,
                  count, type, indices);
    LogLine(line);
    if (fn != nullptr) fn(mode, count, type, indices);
}
