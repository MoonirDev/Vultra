// Vultra OpenGL proxy.
//
// Exports the opengl32 entry points the OpenGL test app resolves and forwards
// them to the real System32\opengl32.dll. glDrawElements is intercepted to log
// the draw (and later to capture it). It is staged beside an application as
// opengl32.dll and never installed over the system DLL.

#include <windows.h>

#include <cstdio>
#include <string>

namespace {

INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;
HMODULE g_real = nullptr;

BOOL CALLBACK InitReal(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;
    std::wstring requested(directory, length);
    requested += L"\\opengl32.dll";
    HMODULE loaded = LoadLibraryW(requested.c_str());
    if (loaded == nullptr) return TRUE;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitReal), &self);
    if (loaded == self) {
        FreeLibrary(loaded);
        return TRUE;
    }
    wchar_t loaded_path[MAX_PATH] = {};
    const DWORD loaded_length = GetModuleFileNameW(loaded, loaded_path, MAX_PATH);
    if (loaded_length == 0 || loaded_length >= MAX_PATH ||
        _wcsicmp(loaded_path, requested.c_str()) != 0) {
        FreeLibrary(loaded);
        return TRUE;
    }
    g_real = loaded;
    return FALSE;
}

HMODULE Real() {
    InitOnceExecuteOnce(&g_init_once, InitReal, nullptr, nullptr);
    return g_real;
}

template <typename Fn>
Fn Proc(const char* name) {
    HMODULE module = Real();
    return module != nullptr ? reinterpret_cast<Fn>(GetProcAddress(module, name))
                             : nullptr;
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

// --- Forwarded entry points -------------------------------------------------

extern "C" HGLRC vultra_wglCreateContext(HDC dc) {
    using Fn = HGLRC(WINAPI*)(HDC);
    static const auto fn = Proc<Fn>("wglCreateContext");
    return fn != nullptr ? fn(dc) : nullptr;
}

extern "C" BOOL vultra_wglMakeCurrent(HDC dc, HGLRC context) {
    using Fn = BOOL(WINAPI*)(HDC, HGLRC);
    static const auto fn = Proc<Fn>("wglMakeCurrent");
    return fn != nullptr ? fn(dc, context) : FALSE;
}

extern "C" BOOL vultra_wglDeleteContext(HGLRC context) {
    using Fn = BOOL(WINAPI*)(HGLRC);
    static const auto fn = Proc<Fn>("wglDeleteContext");
    return fn != nullptr ? fn(context) : FALSE;
}

extern "C" PROC vultra_wglGetProcAddress(LPCSTR name) {
    using Fn = PROC(WINAPI*)(LPCSTR);
    static const auto fn = Proc<Fn>("wglGetProcAddress");
    return fn != nullptr ? fn(name) : nullptr;
}

extern "C" void glGenTextures(int count, unsigned int* textures) {
    using Fn = void(WINAPI*)(int, unsigned int*);
    static const auto fn = Proc<Fn>("glGenTextures");
    if (fn != nullptr) fn(count, textures);
}

extern "C" void glBindTexture(unsigned int target, unsigned int texture) {
    using Fn = void(WINAPI*)(unsigned int, unsigned int);
    static const auto fn = Proc<Fn>("glBindTexture");
    if (fn != nullptr) fn(target, texture);
}

extern "C" void glTexImage2D(unsigned int target, int level, int internal_format,
                            int width, int height, int border,
                            unsigned int format, unsigned int type,
                            const void* pixels) {
    using Fn = void(WINAPI*)(unsigned int, int, int, int, int, int, unsigned int,
                            unsigned int, const void*);
    static const auto fn = Proc<Fn>("glTexImage2D");
    if (fn != nullptr) {
        fn(target, level, internal_format, width, height, border, format, type,
           pixels);
    }
}

extern "C" void glViewport(int x, int y, int width, int height) {
    using Fn = void(WINAPI*)(int, int, int, int);
    static const auto fn = Proc<Fn>("glViewport");
    if (fn != nullptr) fn(x, y, width, height);
}

extern "C" void glClearColor(float r, float g, float b, float a) {
    using Fn = void(WINAPI*)(float, float, float, float);
    static const auto fn = Proc<Fn>("glClearColor");
    if (fn != nullptr) fn(r, g, b, a);
}

extern "C" void glClear(unsigned int mask) {
    using Fn = void(WINAPI*)(unsigned int);
    static const auto fn = Proc<Fn>("glClear");
    if (fn != nullptr) fn(mask);
}

extern "C" void glReadPixels(int x, int y, int width, int height,
                            unsigned int format, unsigned int type, void* pixels) {
    using Fn = void(WINAPI*)(int, int, int, int, unsigned int, unsigned int, void*);
    static const auto fn = Proc<Fn>("glReadPixels");
    if (fn != nullptr) fn(x, y, width, height, format, type, pixels);
}

extern "C" void glGenBuffers(int count, unsigned int* buffers) {
    using Fn = void(WINAPI*)(int, unsigned int*);
    static const auto fn = Proc<Fn>("glGenBuffers");
    if (fn != nullptr) fn(count, buffers);
}

extern "C" void glBindBuffer(unsigned int target, unsigned int buffer) {
    using Fn = void(WINAPI*)(unsigned int, unsigned int);
    static const auto fn = Proc<Fn>("glBindBuffer");
    if (fn != nullptr) fn(target, buffer);
}

extern "C" void glBufferData(unsigned int target, ptrdiff_t size,
                            const void* data, unsigned int usage) {
    using Fn = void(WINAPI*)(unsigned int, ptrdiff_t, const void*, unsigned int);
    static const auto fn = Proc<Fn>("glBufferData");
    if (fn != nullptr) fn(target, size, data, usage);
}

// --- Intercepted draw -------------------------------------------------------

extern "C" void glDrawElements(unsigned int mode, int count, unsigned int type,
                               const void* indices) {
    using Fn = void(WINAPI*)(unsigned int, int, unsigned int, const void*);
    static const auto fn = Proc<Fn>("glDrawElements");
    char line[256] = {};
    std::snprintf(line, sizeof(line),
                  "draw_elements mode=%u count=%d type=%u indices=%p", mode,
                  count, type, indices);
    LogLine(line);
    if (fn != nullptr) fn(mode, count, type, indices);
}
