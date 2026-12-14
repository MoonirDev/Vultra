// Vultra D3D12Core pass-through proxy (first increment).
//
// d3d12.dll (the Agility loader stub) forwards into D3D12Core.dll, which
// exports only D3D12GetInterface and D3D12SDKVersion. Staging this proxy as
// D3D12Core.dll keeps the stub's pairing intact (SDKVersion is forwarded) and
// lets us log every interface the runtime acquires - the entry point for a
// D3D12 translation path. It does not translate anything yet.

#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <string>

namespace {

struct RealCoreState {
    HMODULE module = nullptr;
    std::wstring path;
};

RealCoreState g_state;
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK InitRealCore(PINIT_ONCE, PVOID, PVOID*) {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitRealCore), &self);
    // Prefer the renamed real core beside this proxy (the game ships a
    // matching Agility pair), then fall back to the system copy.
    wchar_t self_path[MAX_PATH] = {};
    std::wstring requested;
    if (GetModuleFileNameW(self, self_path, MAX_PATH) != 0) {
        std::wstring local(self_path);
        const size_t slash = local.find_last_of(L"\\");
        if (slash != std::wstring::npos) {
            requested = local.substr(0, slash + 1) + L"D3D12Core_real.dll";
        }
    }
    HMODULE loaded = requested.empty() ? nullptr : LoadLibraryW(requested.c_str());
    if (loaded == nullptr) {
        wchar_t directory[MAX_PATH] = {};
        const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) return TRUE;
        requested.assign(directory, length);
        requested += L"\\D3D12Core.dll";
        loaded = LoadLibraryW(requested.c_str());
    }
    if (loaded == nullptr) return TRUE;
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
    g_state.module = loaded;
    g_state.path.assign(loaded_path, loaded_length);
    return TRUE;
}

HMODULE LoadRealCore() {
    InitOnceExecuteOnce(&g_init_once, InitRealCore, nullptr, nullptr);
    return g_state.module;
}

template <typename T>
T RealProc(const char* name) {
    HMODULE module = LoadRealCore();
    if (module == nullptr) return nullptr;
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

void LogLine(const std::string& line) {
    wchar_t path[MAX_PATH] = {};
    DWORD length = GetEnvironmentVariableW(L"VULTRA_D3D12_LOG", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        length = GetTempPathW(MAX_PATH, path);
        if (length == 0 || length + 20 >= MAX_PATH) return;
        wcscat_s(path, L"vultra-d3d12core.log");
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

std::string GuidText(const GUID& guid) {
    char text[64] = {};
    std::snprintf(text, sizeof(text),
                  "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                  guid.Data1, guid.Data2, guid.Data3, guid.Data4[0],
                  guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4],
                  guid.Data4[5], guid.Data4[6], guid.Data4[7]);
    return text;
}

} // namespace

extern "C" HRESULT WINAPI D3D12GetInterface(REFCLSID rclsid, REFIID riid,
                                           void** debug) {
    using Fn = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    const Fn fn = RealProc<Fn>("D3D12GetInterface");
    if (fn == nullptr) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    const HRESULT hr = fn(rclsid, riid, debug);
    LogLine("D3D12GetInterface clsid=" + GuidText(rclsid) +
            " riid=" + GuidText(riid) + " hr=0x" +
            std::to_string(static_cast<unsigned>(hr)) +
            " ptr=" + std::to_string(reinterpret_cast<uintptr_t>(
                        debug != nullptr ? *debug : nullptr)));
    return hr;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        if (g_state.module != nullptr) FreeLibrary(g_state.module);
        g_state.module = nullptr;
    }
    return TRUE;
}
