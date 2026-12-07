// Vultra D3DCompiler proxy.
//
// Captures the HLSL source and compiled DXBC blob passed through D3DCompile
// when VULTRA_SHADER_CAPTURE_DIR is set. It forwards the call unchanged to the
// real System32\d3dcompiler_47.dll. It is staged as d3dcompiler_47.dll beside
// the test app; it is never installed system-wide.

#include <windows.h>

#include <d3dcompiler.h>

#include <atomic>
#include <cctype>
#include <mutex>
#include <string>

namespace {

struct RealCompilerState {
    HMODULE module = nullptr;
    std::wstring path;
};

RealCompilerState g_state;
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;
std::atomic<uint32_t> g_shader_index{0};
std::mutex g_manifest_mutex;

std::string SanitizeName(const char* value, const char* fallback) {
    std::string result;
    if (value != nullptr) {
        for (const char character : std::string(value)) {
            const auto uch = static_cast<unsigned char>(character);
            if (std::isalnum(uch) != 0 || character == '_' || character == '-' ||
                character == '.') {
                result.push_back(character);
            } else {
                result.push_back('_');
            }
            if (result.size() >= 64) break;
        }
    }
    if (result.empty() || result == "." || result == "..") result = fallback;
    return result;
}

BOOL CALLBACK InitRealCompiler(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;
    std::wstring requested(directory, length);
    requested += L"\\d3dcompiler_47.dll";
    HMODULE loaded = LoadLibraryW(requested.c_str());
    if (loaded == nullptr) return TRUE;

    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitRealCompiler), &self);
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

HMODULE LoadRealCompiler() {
    InitOnceExecuteOnce(&g_init_once, InitRealCompiler, nullptr, nullptr);
    return g_state.module;
}

template <typename T>
T RealProc(const char* name) {
    HMODULE module = LoadRealCompiler();
    if (module == nullptr) return nullptr;
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

std::wstring CaptureDirectory() {
    wchar_t directory[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_SHADER_CAPTURE_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    return std::wstring(directory, length);
}

bool WriteAll(const std::wstring& path, const void* data, size_t size) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = ::WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr) != FALSE &&
                    written == size;
    CloseHandle(file);
    return ok;
}

bool AppendManifest(const std::wstring& path, const std::string& line) {
    std::lock_guard<std::mutex> lock(g_manifest_mutex);
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok =
        ::WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr) !=
            FALSE &&
        written == line.size();
    CloseHandle(file);
    return ok;
}

const char* StageFromTarget(const char* target) {
    if (target == nullptr) return "unknown";
    if (target[0] == 'v' && target[1] == 's') return "vs";
    if (target[0] == 'p' && target[1] == 's') return "ps";
    if (target[0] == 'c' && target[1] == 's') return "cs";
    if (target[0] == 'g' && target[1] == 's') return "gs";
    if (target[0] == 'h' && target[1] == 's') return "hs";
    if (target[0] == 'd' && target[1] == 's') return "ds";
    return "unknown";
}

void CaptureShader(LPCVOID source, SIZE_T source_size, LPCSTR entry, LPCSTR target,
                   ID3DBlob* blob) {
    const std::wstring directory = CaptureDirectory();
    if (directory.empty()) return;
    if (!CreateDirectoryW(directory.c_str(), nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        return;
    }
    const uint32_t index = g_shader_index.fetch_add(1, std::memory_order_relaxed);
    const std::string entry_text = SanitizeName(entry, "main");
    const std::string target_text = SanitizeName(target, "unknown");
    const std::string base = "shader_" + std::to_string(index) + "_" + entry_text + "_" +
                             target_text;
    const std::wstring base_path = directory + L"\\" + std::wstring(base.begin(), base.end());
    const std::wstring source_path = base_path + L".hlsl";
    const std::wstring blob_path = base_path + L".dxbc";
    const bool source_ok = source != nullptr && source_size > 0 &&
                           WriteAll(source_path, source, static_cast<size_t>(source_size));
    bool blob_ok = false;
    if (blob != nullptr) {
        blob_ok = WriteAll(blob_path, blob->GetBufferPointer(), blob->GetBufferSize());
    }
    std::string line = "stage=";
    line += StageFromTarget(target);
    line += " entry=" + entry_text + " target=" + target_text;
    if (source_ok) line += " source=" + base + ".hlsl";
    if (blob_ok) line += " bytecode=" + base + ".dxbc";
    line += "\n";
    if (!AppendManifest(directory + L"\\manifest.txt", line)) {
        const std::string diagnostic = "manifest append failed: " + line;
        WriteAll(directory + L"\\manifest_error.txt", diagnostic.data(), diagnostic.size());
    }
}

} // namespace

extern "C" HRESULT WINAPI D3DCompile(LPCVOID pSrcData, SIZE_T SrcDataSize, LPCSTR pSourceName,
                                     const D3D_SHADER_MACRO* pDefines, ID3DInclude* pInclude,
                                     LPCSTR pEntrypoint, LPCSTR pTarget, UINT Flags1, UINT Flags2,
                                     ID3DBlob** ppCode, ID3DBlob** ppErrorMsgs) {
    using Fn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
                                LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    const Fn fn = RealProc<Fn>("D3DCompile");
    if (fn == nullptr) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    const HRESULT hr = fn(pSrcData, SrcDataSize, pSourceName, pDefines, pInclude, pEntrypoint,
                          pTarget, Flags1, Flags2, ppCode, ppErrorMsgs);
    CaptureShader(pSrcData, SrcDataSize, pEntrypoint, pTarget,
                  SUCCEEDED(hr) && ppCode != nullptr ? *ppCode : nullptr);
    return hr;
}

extern "C" const wchar_t* WINAPI VultraProxyGetRealDllPath() {
    LoadRealCompiler();
    return g_state.path.c_str();
}
