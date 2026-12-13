#include "vultra/benchmark/live_shared_harness.hpp"

#include "vultra/core/platform.hpp"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace vultra::bench {

bool ExternalLiveEvidenceMatches(bool external_requested,
                                 bool translator_export_present,
                                 const char* translator) {
    if (!external_requested) return true;
    return translator_export_present && translator != nullptr &&
           std::strcmp(translator, "external-backend") == 0;
}

namespace {

// Restores a process environment variable on scope exit so repeated harness
// calls and later tests do not inherit external/validation settings.
class ScopedEnvironment {
public:
    ScopedEnvironment(const wchar_t* name, const wchar_t* value) : name_(name) {
        const DWORD length = GetEnvironmentVariableW(name, nullptr, 0);
        if (length > 0) {
            previous_.resize(length);
            const DWORD written =
                GetEnvironmentVariableW(name, previous_.data(), length);
            if (written > 0 && written < length) {
                previous_.resize(written);
                had_previous_ = true;
            }
        }
        set_ok_ = SetEnvironmentVariableW(name, value) != 0;
    }

    ~ScopedEnvironment() {
        SetEnvironmentVariableW(name_.c_str(),
                                had_previous_ ? previous_.c_str() : nullptr);
    }

    bool set_ok() const { return set_ok_; }

private:
    std::wstring name_;
    std::wstring previous_;
    bool had_previous_ = false;
    bool set_ok_ = false;
};

using Microsoft::WRL::ComPtr;


std::string HrString(HRESULT hr) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned>(hr));
    return buffer;
}

bool Check(HRESULT hr, const char* operation, std::string* error) {
    if (SUCCEEDED(hr)) return true;
    if (error) *error = std::string(operation) + " failed (" + HrString(hr) + ")";
    return false;
}

std::string LuidString(uint64_t luid) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%016llX",
                  static_cast<unsigned long long>(luid));
    return buffer;
}

struct HandleGuard {
    HANDLE handle = nullptr;
    ~HandleGuard() {
        if (handle != nullptr) CloseHandle(handle);
    }
};

bool ReadBinary(const std::filesystem::path& path, std::vector<uint8_t>* data,
                std::string* error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        if (error) *error = "could not open " + platform::Utf8FromWide(path.wstring());
        return false;
    }
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    if (size < 0 || size > 64ll * 1024 * 1024) {
        if (error) *error = "capture reference size is invalid";
        return false;
    }
    stream.seekg(0, std::ios::beg);
    data->resize(static_cast<size_t>(size));
    stream.read(reinterpret_cast<char*>(data->data()), size);
    if (!stream.good() && !stream.eof()) {
        if (error) *error = "could not read capture reference";
        return false;
    }
    return true;
}

bool ParseManifest(const std::filesystem::path& path, uint32_t* width,
                   uint32_t* height, uint32_t* format, std::string* error) {
    const auto text = platform::ReadTextFile(path);
    if (!text) {
        if (error) *error = "could not read capture manifest";
        return false;
    }
    const auto parse = [&](const char* key, uint32_t* value) {
        const size_t position = text->find(key);
        if (position == std::string::npos) return false;
        const char* begin = text->c_str() + position + std::strlen(key);
        char* end = nullptr;
        const unsigned long parsed = std::strtoul(begin, &end, 10);
        if (end == begin || parsed == 0 || parsed > UINT32_MAX) return false;
        *value = static_cast<uint32_t>(parsed);
        return true;
    };
    if (!parse("rtv_width=", width) || !parse("rtv_height=", height) ||
        !parse("rtv_format=", format)) {
        if (error) *error = "capture manifest is missing rtv dimensions/format";
        return false;
    }
    return true;
}

struct D3d11Module {
    HMODULE module = nullptr;
    using CreateFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                      const D3D_FEATURE_LEVEL*, UINT, UINT,
                                      ID3D11Device**, D3D_FEATURE_LEVEL*,
                                      ID3D11DeviceContext**);
    CreateFn create = nullptr;

    ~D3d11Module() {
        if (module != nullptr) FreeLibrary(module);
    }

    bool Load(std::string* error) {
        module = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module == nullptr) {
            if (error) *error = "could not load System32\\d3d11.dll";
            return false;
        }
        create = reinterpret_cast<CreateFn>(GetProcAddress(module, "D3D11CreateDevice"));
        if (create == nullptr) {
            if (error) *error = "D3D11CreateDevice export is missing";
            return false;
        }
        return true;
    }
};

struct LiveHelper {
    HMODULE module = nullptr;
    using VersionFn = unsigned (*)();
    using SharedGpuFn = int (*)(const char*, void*, unsigned, unsigned, unsigned,
                                unsigned long long, int, int, unsigned*, char*, size_t);
    using SharedFlaggedFn = int (*)(const char*, void*, void*, unsigned, unsigned,
                                    unsigned, unsigned long long, int, int,
                                    const unsigned*, char*, size_t);
    using ValidationFn = int (*)();
    using ValidationErrorsFn = unsigned (*)();
    using TranslatorFn = const char* (*)();
    using DenormFn = int (*)();
    using GpuNameFn = const char* (*)();
    VersionFn version = nullptr;
    SharedGpuFn shared_gpu = nullptr;
    SharedFlaggedFn shared_flagged = nullptr;
    using LiveBeforeFn = int (*)(const char*, void*, void*, void*, unsigned,
                                 unsigned, unsigned, unsigned long long, int, int,
                                 const unsigned*, char*, size_t);
    LiveBeforeFn live_before = nullptr;
    using LiveDepthFn = int (*)(const char*, void*, void*, void*, void*, unsigned,
                                unsigned, unsigned, unsigned long long, int,
                                const unsigned*, char*, size_t);
    LiveDepthFn live_depth = nullptr;
    using LiveDepthReferenceFn = int (*)(
        const char*, void*, void*, void*, void*, void*, void*, unsigned,
        unsigned, const unsigned*, const unsigned*, const unsigned*, unsigned,
        unsigned, const unsigned*, const unsigned*, unsigned, unsigned,
        unsigned, unsigned long long, int, char*, size_t);
    LiveDepthReferenceFn live_depth_reference = nullptr;
    ValidationFn validation = nullptr;
    ValidationErrorsFn validation_errors = nullptr;
    TranslatorFn translator = nullptr;
    DenormFn denorm = nullptr;
    GpuNameFn gpu_name = nullptr;

    ~LiveHelper() {
        if (module != nullptr) FreeLibrary(module);
    }

    bool Load(std::string* error) {
        wchar_t path[MAX_PATH] = {};
        DWORD length = GetEnvironmentVariableW(L"VULTRA_LIVE_RENDERER", path, MAX_PATH);
        if (length >= MAX_PATH) {
            if (error) *error = "VULTRA_LIVE_RENDERER is too long";
            return false;
        }
        if (length > 0) {
            const bool absolute =
                (length >= 3 && path[1] == L':' &&
                 (path[2] == L'\\' || path[2] == L'/')) ||
                (length >= 2 && path[0] == L'\\' && path[1] == L'\\');
            if (!absolute) {
                if (error) *error = "VULTRA_LIVE_RENDERER must be an absolute path";
                return false;
            }
        } else {
            wchar_t executable[MAX_PATH] = {};
            const DWORD executable_length =
                GetModuleFileNameW(nullptr, executable, MAX_PATH);
            if (executable_length == 0 || executable_length >= MAX_PATH) {
                if (error) *error = "could not resolve the harness executable path";
                return false;
            }
            std::filesystem::path dll(executable);
            dll = dll.parent_path() / L"vultra_live_render.dll";
            const std::wstring text = dll.wstring();
            length = static_cast<DWORD>(text.size());
            if (length >= MAX_PATH) {
                if (error) *error = "helper DLL path is too long";
                return false;
            }
            wcsncpy_s(path, text.c_str(), _TRUNCATE);
        }
        const std::wstring file_name =
            std::filesystem::path(path).filename().wstring();
        if (_wcsicmp(file_name.c_str(), L"vultra_live_render.dll") != 0) {
            if (error) *error = "VULTRA_LIVE_RENDERER must name vultra_live_render.dll";
            return false;
        }
        module = LoadLibraryW(path);
        if (module == nullptr) {
            if (error) *error = "could not load vultra_live_render.dll";
            return false;
        }
        version = reinterpret_cast<VersionFn>(
            GetProcAddress(module, "VultraLiveRenderAbiVersion"));
        shared_gpu = reinterpret_cast<SharedGpuFn>(
            GetProcAddress(module, "VultraLiveRenderSharedGpu"));
        shared_flagged = reinterpret_cast<SharedFlaggedFn>(
            GetProcAddress(module, "VultraLiveRenderSharedFlagged"));
        live_before = reinterpret_cast<LiveBeforeFn>(
            GetProcAddress(module, "VultraLiveRenderSharedFlaggedLiveBefore"));
        live_depth = reinterpret_cast<LiveDepthFn>(
            GetProcAddress(module, "VultraLiveRenderSharedFlaggedLiveDepth"));
        live_depth_reference = reinterpret_cast<LiveDepthReferenceFn>(
            GetProcAddress(module,
                           "VultraLiveRenderSharedFlaggedLiveDepthReference"));
        validation = reinterpret_cast<ValidationFn>(
            GetProcAddress(module, "VultraLiveRenderLastValidationEnabled"));
        validation_errors = reinterpret_cast<ValidationErrorsFn>(
            GetProcAddress(module, "VultraLiveRenderLastValidationErrorCount"));
        translator = reinterpret_cast<TranslatorFn>(
            GetProcAddress(module, "VultraLiveRenderLastTranslator"));
        denorm = reinterpret_cast<DenormFn>(
            GetProcAddress(module, "VultraLiveRenderLastDenormFallback"));
        gpu_name = reinterpret_cast<GpuNameFn>(
            GetProcAddress(module, "VultraLiveRenderLastGpuName"));
        if (version == nullptr || shared_gpu == nullptr) {
            if (error) *error = "helper is missing ABI-3+ shared-GPU exports";
            return false;
        }
        if (version() < 3 || !LiveSharedHelperAbiSupported(version())) {
            if (error) *error = "helper ABI is not 3-10";
            return false;
        }
        return true;
    }
};

bool CreateUnsupportedVertexFormatCapture(const std::filesystem::path& source,
                                          const std::filesystem::path& destination,
                                          std::string* error) {
    std::error_code ec;
    std::filesystem::copy(source, destination,
                          std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::overwrite_existing,
                          ec);
    if (ec) {
        if (error) *error = "could not copy the vertex-format capture";
        std::error_code cleanup_ec;
        std::filesystem::remove_all(destination, cleanup_ec);
        return false;
    }
    const auto layout = destination / "input_layout.txt";
    auto text = platform::ReadTextFile(layout);
    if (!text) {
        if (error) *error = "could not read the vertex-format layout";
        std::error_code cleanup_ec;
        std::filesystem::remove_all(destination, cleanup_ec);
        return false;
    }
    const std::string filter = "semantic=POSITION semantic_index=0 format=6";
    const auto position = text->find(filter);
    if (position == std::string::npos) {
        if (error) *error = "vertex-format capture has no POSITION format=6";
        std::error_code cleanup_ec;
        std::filesystem::remove_all(destination, cleanup_ec);
        return false;
    }
    text->replace(position, filter.size(),
                  "semantic=POSITION semantic_index=0 format=99");
    if (!platform::WriteTextFile(layout, *text)) {
        if (error) *error = "could not write the vertex-format layout";
        std::error_code cleanup_ec;
        std::filesystem::remove_all(destination, cleanup_ec);
        return false;
    }
    return true;
}

bool CompareReference(const D3D11_MAPPED_SUBRESOURCE& mapped,
                      const std::vector<uint8_t>& reference, uint32_t width,
                      uint32_t height, uint64_t* mismatched_bytes,
                      uint32_t* max_delta) {    uint64_t mismatches = 0;
    uint32_t maximum = 0;
    for (uint32_t y = 0; y < height; ++y) {
        const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                          static_cast<size_t>(y) * mapped.RowPitch;
        const auto* expected = reference.data() + static_cast<size_t>(y) * width * 4;
        for (uint32_t x = 0; x < width * 4; ++x) {
            const uint32_t difference =
                static_cast<uint32_t>(std::abs(static_cast<int>(row[x]) -
                                               static_cast<int>(expected[x])));
            maximum = (std::max)(maximum, difference);
            if (row[x] != expected[x]) ++mismatches;
        }
    }
    *mismatched_bytes = mismatches;
    *max_delta = maximum;
    return mismatches == 0;
}

bool RunNegativeCase(const char* name, LiveHelper& helper, const char* capture,
                     void* handle, uint32_t width, uint32_t height, uint32_t format,
                     uint64_t luid, const char* expected_error,
                     LiveSharedCase* result) {    unsigned checksum[4] = {};
    char error[256] = {};
    const int status = helper.shared_gpu(capture, handle, width, height, format,
                                         luid, 1, 1, checksum, error, sizeof(error));
    result->name = name;
    result->error = error;
    const bool error_matches =
        expected_error == nullptr || expected_error[0] == '\0' ||
        result->error.find(expected_error) != std::string::npos;
    result->passed = status == 0 && error_matches;
    return result->passed;
}

bool RunFlaggedNegativeCase(const char* name, LiveHelper& helper,
                            const char* capture, void* handle, void* flag_handle,
                            uint32_t width, uint32_t height, uint32_t format,
                            uint64_t luid, const unsigned* expected,
                            const char* expected_error,
                            LiveSharedCase* result) {
    char error[256] = {};
    const int status = helper.shared_flagged(capture, handle, flag_handle, width,
                                             height, format, luid, 1, 1, expected,
                                             error, sizeof(error));
    result->name = name;
    result->error = error;
    const bool error_matches =
        expected_error == nullptr || expected_error[0] == '\0' ||
        result->error.find(expected_error) != std::string::npos;
    result->passed = status == 0 && error_matches;
    return result->passed;
}

} // namespace

LiveSharedHarnessResult RunLiveSharedHarness(const std::string& capture_dir,
                                             uint32_t gpu_index, bool validation,
                                             const std::string& shader_dir,
                                             bool external_backend,
                                             bool flag_test,
                                             bool depth_live,
                                             bool poison_before,
                                             bool depth_reference,
                                              const std::string& chain_capture_dir,
                                              int second_gpu_index,
                                              const std::string& chain2_capture_dir,
                                              const std::string& chain3_capture_dir,
                                              const std::string& chain4_capture_dir,
                                              const std::string& chain5_capture_dir) {
    LiveSharedHarnessResult result;
    result.capture_dir = capture_dir;
    result.gpu_index = gpu_index;
    result.validation_requested = validation;
    result.flag_test = flag_test;
    result.translator = "unknown";
    std::wstring shader_value;
    if (external_backend) {
        if (shader_dir.empty()) {
            result.outcome = "setup-failed";
            result.error = "external live-shared run requires a shader directory";
            return result;
        }
        shader_value = platform::WideFromUtf8(shader_dir);
    }
    ScopedEnvironment external_env(L"VULTRA_LIVE_RENDER_EXTERNAL",
                                   external_backend ? L"1" : L"0");
    ScopedEnvironment shader_env(L"VULTRA_LIVE_RENDER_SHADER_DIR",
                                 shader_value.c_str());
    ScopedEnvironment validation_env(L"VULTRA_LIVE_RENDER_VALIDATION",
                                     validation ? L"1" : L"0");
    if (!external_env.set_ok() || !shader_env.set_ok() ||
        !validation_env.set_ok()) {
        result.outcome = "setup-failed";
        result.error = "could not set the live-render environment";
        return result;
    }
    std::string error;
    const std::filesystem::path capture = platform::WideFromUtf8(capture_dir);
    if (!ParseManifest(capture / "manifest.txt", &result.width, &result.height,
                       &result.dxgi_format, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    if (result.dxgi_format != 28 && result.dxgi_format != 29) {
        result.outcome = "unsupported";
        result.error = "harness currently supports R8G8B8A8 UNORM/SRGB captures";
        return result;
    }
    std::vector<uint8_t> reference;
    if (!ReadBinary(capture / "rtv_after.bin", &reference, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const size_t expected_size =
        static_cast<size_t>(result.width) * result.height * 4;
    if (reference.size() != expected_size) {
        result.outcome = "setup-failed";
        result.error = "rtv_after.bin size does not match manifest dimensions";
        return result;
    }

    D3d11Module d3d11;
    if (!d3d11.Load(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    ComPtr<IDXGIFactory1> factory;
    if (!Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1",
               &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapters1(gpu_index, &adapter)) || adapter == nullptr) {
        result.outcome = "setup-failed";
        result.error = "requested DXGI adapter index is not available";
        return result;
    }
    DXGI_ADAPTER_DESC1 adapter_desc{};
    if (FAILED(adapter->GetDesc1(&adapter_desc))) {
        result.outcome = "setup-failed";
        result.error = "could not read the DXGI adapter description";
        return result;
    }
    result.gpu_name = platform::Utf8FromWide(adapter_desc.Description);
    uint64_t luid = 0;
    std::memcpy(&luid, &adapter_desc.AdapterLuid, sizeof(luid));
    result.luid = LuidString(luid);

    LiveHelper helper;
    if (!helper.Load(&error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    result.helper_abi = helper.version();
    if (flag_test && (result.helper_abi < 4 || helper.shared_flagged == nullptr)) {
        result.outcome = "unsupported";
        result.error = "flag test requires ABI 4 VultraLiveRenderSharedFlagged";
        return result;
    }

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                        D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = d3d11.create(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                              D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                              static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                              device.GetAddressOf(), &feature_level,
                              context.GetAddressOf());
    if (!Check(hr, "D3D11CreateDevice", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = result.width;
    desc.Height = result.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags =
        D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ComPtr<ID3D11Texture2D> shared_texture;
    hr = device->CreateTexture2D(&desc, nullptr, shared_texture.GetAddressOf());
    if (!Check(hr, "CreateTexture2D (shared typeless)", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    ComPtr<IDXGIResource1> resource;
    hr = shared_texture.As(&resource);
    if (!Check(hr, "IDXGIResource1 query", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    HANDLE handle = nullptr;
    hr = resource->CreateSharedHandle(
        nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr,
        &handle);
    if (!Check(hr, "CreateSharedHandle", &error) || handle == nullptr) {
        result.outcome = "setup-failed";
        result.error = error.empty() ? "CreateSharedHandle returned null" : error;
        return result;
    }
    HandleGuard handle_guard{handle};

    D3D11_TEXTURE2D_DESC flag_desc{};
    ComPtr<ID3D11Texture2D> flag_texture;
    HandleGuard flag_guard{};
    if (flag_test || depth_live) {
        flag_desc.Width = 1;
        flag_desc.Height = 1;
        flag_desc.MipLevels = 1;
        flag_desc.ArraySize = 1;
        flag_desc.Format = DXGI_FORMAT_R8_UINT;
        flag_desc.SampleDesc.Count = 1;
        flag_desc.Usage = D3D11_USAGE_DEFAULT;
        flag_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        flag_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                              D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        hr = device->CreateTexture2D(&flag_desc, nullptr, flag_texture.GetAddressOf());
        if (!Check(hr, "CreateTexture2D (shared flag)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        ComPtr<IDXGIResource1> flag_resource;
        hr = flag_texture.As(&flag_resource);
        if (!Check(hr, "IDXGIResource1 query (flag)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        hr = flag_resource->CreateSharedHandle(
            nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr,
            &flag_guard.handle);
        if (!Check(hr, "CreateSharedHandle (flag)", &error) ||
            flag_guard.handle == nullptr) {
            result.outcome = "setup-failed";
            result.error = error.empty() ? "CreateSharedHandle (flag) returned null"
                                         : error;
            return result;
        }
    }

    // Poison the shared texture so a helper that returns success without
    // writing cannot accidentally match the reference.
    D3D11_RENDER_TARGET_VIEW_DESC rtv_desc{};
    rtv_desc.Format = result.dxgi_format == 29
                          ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                          : DXGI_FORMAT_R8G8B8A8_UNORM;
    rtv_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11RenderTargetView> poison_rtv;
    hr = device->CreateRenderTargetView(shared_texture.Get(), &rtv_desc,
                                        poison_rtv.GetAddressOf());
    if (!Check(hr, "CreateRenderTargetView (poison)", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    const float poison_color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    context->ClearRenderTargetView(poison_rtv.Get(), poison_color);
    context->Flush();
    D3D11_QUERY_DESC poison_query_desc{};
    poison_query_desc.Query = D3D11_QUERY_EVENT;
    ComPtr<ID3D11Query> poison_query;
    hr = device->CreateQuery(&poison_query_desc, poison_query.GetAddressOf());
    if (!Check(hr, "CreateQuery (poison)", &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    context->End(poison_query.Get());
    HRESULT poison_wait = S_FALSE;
    for (int i = 0; i < 5000 && poison_wait == S_FALSE; ++i) {
        poison_wait = context->GetData(poison_query.Get(), nullptr, 0, 0);
        if (poison_wait == S_FALSE) Sleep(1);
    }
    if (poison_wait != S_OK) {
        result.outcome = "setup-failed";
        result.error = "poison clear did not complete";
        return result;
    }

    if (depth_live) {
        if (helper.live_depth == nullptr || result.helper_abi < 7) {
            result.outcome = "unsupported";
            result.error =
                "depth live case requires ABI 7 VultraLiveRenderSharedFlaggedLiveDepth";
            return result;
        }
        std::vector<uint8_t> before_pixels;
        std::vector<uint8_t> depth_pixels;
        if (!ReadBinary(capture / "rtv_before.bin", &before_pixels, &error) ||
            before_pixels.size() != expected_size) {
            result.outcome = "setup-failed";
            result.error = error.empty() ? "rtv_before.bin size mismatch" : error;
            return result;
        }
        if (!ReadBinary(capture / "depth_before.bin", &depth_pixels, &error) ||
            depth_pixels.size() != expected_size * 2) {
            result.outcome = "setup-failed";
            result.error = error.empty() ? "depth_before.bin size mismatch" : error;
            return result;
        }

        D3D11_TEXTURE2D_DESC before_desc = desc;
        ComPtr<ID3D11Texture2D> before_texture;
        hr = device->CreateTexture2D(&before_desc, nullptr,
                                     before_texture.GetAddressOf());
        if (!Check(hr, "CreateTexture2D (live before)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        ComPtr<IDXGIResource1> before_resource;
        hr = before_texture.As(&before_resource);
        if (!Check(hr, "IDXGIResource1 query (live before)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        HANDLE before_handle = nullptr;
        hr = before_resource->CreateSharedHandle(
            nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
            nullptr, &before_handle);
        if (!Check(hr, "CreateSharedHandle (live before)", &error) ||
            before_handle == nullptr) {
            result.outcome = "setup-failed";
            result.error = error.empty() ? "CreateSharedHandle (live before) failed"
                                         : error;
            return result;
        }
        HandleGuard before_guard{before_handle};
        ComPtr<IDXGIKeyedMutex> before_mutex;
        hr = before_texture.As(&before_mutex);
        if (!Check(hr, "IDXGIKeyedMutex query (live before)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        if (before_mutex->AcquireSync(0, 5000) != S_OK) {
            result.outcome = "failed";
            result.error = "before AcquireSync failed";
            return result;
        }
        if (poison_before) {
            // Control: seed the shared before texture with content that is not
            // the capture, so exact matching proves the live data is consumed.
            std::vector<uint8_t> poison(before_pixels.size());
            for (size_t p = 0; p + 3 < poison.size(); p += 4) {
                poison[p + 0] = 255;
                poison[p + 1] = 0;
                poison[p + 2] = 255;
                poison[p + 3] = 255;
            }
            context->UpdateSubresource(before_texture.Get(), 0, nullptr,
                                       poison.data(), result.width * 4, 0);
        } else {
            context->UpdateSubresource(before_texture.Get(), 0, nullptr,
                                       before_pixels.data(), result.width * 4, 0);
        }
        if (FAILED(before_mutex->ReleaseSync(1))) {
            result.outcome = "failed";
            result.error = "before ReleaseSync failed";
            return result;
        }

        // Legacy shared (KMT) depth-stencil texture seeded with the capture.
        D3D11_TEXTURE2D_DESC depth_desc{};
        depth_desc.Width = result.width;
        depth_desc.Height = result.height;
        depth_desc.MipLevels = 1;
        depth_desc.ArraySize = 1;
        depth_desc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        depth_desc.SampleDesc.Count = 1;
        depth_desc.Usage = D3D11_USAGE_DEFAULT;
        depth_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        depth_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        D3D11_SUBRESOURCE_DATA depth_data{};
        depth_data.pSysMem = depth_pixels.data();
        depth_data.SysMemPitch = result.width * 8;
        ComPtr<ID3D11Texture2D> depth_texture;
        hr = device->CreateTexture2D(&depth_desc, &depth_data,
                                     depth_texture.GetAddressOf());
        if (!Check(hr, "CreateTexture2D (shared depth)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        ComPtr<IDXGIResource> depth_resource;
        hr = depth_texture.As(&depth_resource);
        if (!Check(hr, "IDXGIResource query (shared depth)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        HANDLE depth_handle = nullptr;
        hr = depth_resource->GetSharedHandle(&depth_handle);
        if (!Check(hr, "GetSharedHandle (shared depth)", &error) ||
            depth_handle == nullptr) {
            result.outcome = "setup-failed";
            result.error = error.empty() ? "GetSharedHandle (shared depth) failed"
                                         : error;
            return result;
        }

        const vultra::translate::GpuChecksum expected =
            vultra::translate::ComputeGpuChecksum(reference.data(),
                                                  reference.size());
        ComPtr<ID3D11Texture2D> reference_texture;
        HandleGuard reference_guard{};
        ComPtr<ID3D11Texture2D> bundle_texture;
        HandleGuard bundle_guard{};
        unsigned vb_offsets[3] = {};
        unsigned vb_sizes[3] = {};
        unsigned vb_strides[3] = {};
        unsigned cb_offsets[4] = {};
        unsigned cb_sizes[4] = {};
        unsigned ib_offset = 0;
        unsigned ib_size = 0;
        unsigned bundle_width = 0;
        unsigned bundle_height = 1;
        if (depth_reference) {
            if (helper.live_depth_reference == nullptr) {
                result.outcome = "unsupported";
                result.error = "depth reference case requires "
                               "VultraLiveRenderSharedFlaggedLiveDepthReference";
                return result;
            }
            D3D11_TEXTURE2D_DESC reference_desc = desc;
            hr = device->CreateTexture2D(&reference_desc, nullptr,
                                         reference_texture.GetAddressOf());
            if (!Check(hr, "CreateTexture2D (reference)", &error)) {
                result.outcome = "setup-failed";
                result.error = error;
                return result;
            }
            ComPtr<IDXGIResource1> reference_resource;
            hr = reference_texture.As(&reference_resource);
            if (!Check(hr, "IDXGIResource1 query (reference)", &error) ||
                FAILED(reference_resource->CreateSharedHandle(
                    nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                    nullptr, &reference_guard.handle))) {
                result.outcome = "setup-failed";
                result.error = error.empty() ? "reference shared handle failed" : error;
                return result;
            }
            ComPtr<IDXGIKeyedMutex> reference_mutex;
            hr = reference_texture.As(&reference_mutex);
            if (!Check(hr, "IDXGIKeyedMutex query (reference)", &error) ||
                reference_mutex->AcquireSync(0, 5000) != S_OK) {
                result.outcome = "failed";
                result.error = error.empty() ? "reference AcquireSync failed" : error;
                return result;
            }
            context->UpdateSubresource(reference_texture.Get(), 0, nullptr,
                                       reference.data(), result.width * 4, 0);
            if (FAILED(reference_mutex->ReleaseSync(1))) {
                result.outcome = "failed";
                result.error = "reference ReleaseSync failed";
                return result;
            }
            // Pack the capture's VB/IB/CB data at sequential offsets so the
            // live bundle validation matches; the content itself is only
            // consumed by the single-GPU path.
            std::vector<uint8_t> bundle_bytes;
            {
                // Mirror the proxy layout: every resource is 256-byte aligned
                // and the bundle is packed as an R8 texture of width
                // min(size, 16384).
                const auto append = [&bundle_bytes](const std::vector<uint8_t>& data,
                                                    unsigned* offset,
                                                    unsigned* size) {
                    while (bundle_bytes.size() % 256 != 0) bundle_bytes.push_back(0);
                    *offset = static_cast<unsigned>(bundle_bytes.size());
                    *size = static_cast<unsigned>(data.size());
                    bundle_bytes.insert(bundle_bytes.end(), data.begin(), data.end());
                };
                const auto slots_text =
                    vultra::platform::ReadTextFile(capture / "vb_slots.txt");
                if (slots_text.has_value()) {
                    std::istringstream stream(*slots_text);
                    std::string line;
                    while (std::getline(stream, line)) {
                        unsigned slot = 0;
                        unsigned stride = 0;
                        unsigned offset = 0;
                        unsigned bytes = 0;
                        char file[128] = {};
                        if (sscanf_s(line.c_str(),
                                     "slot=%u stride=%u offset=%u bytes=%u file=%127s",
                                     &slot, &stride, &offset, &bytes, file,
                                     static_cast<unsigned>(sizeof(file))) != 5 ||
                            slot >= 3) {
                            continue;
                        }
                        std::vector<uint8_t> slot_bytes;
                        if (!ReadBinary(capture / file, &slot_bytes, &error)) {
                            result.outcome = "setup-failed";
                            result.error = error;
                            return result;
                        }
                        vb_strides[slot] = stride;
                        append(slot_bytes, &vb_offsets[slot], &vb_sizes[slot]);
                    }
                }
                std::vector<uint8_t> ib_bytes;
                if (!ReadBinary(capture / "ib.bin", &ib_bytes, &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                append(ib_bytes, &ib_offset, &ib_size);
                const char* cb_names[4] = {"vs_cb0.bin", "vs_cb1.bin", "vs_cb2.bin",
                                           "vs_cb3.bin"};
                for (int cb = 0; cb < 4; ++cb) {
                    std::vector<uint8_t> cb_bytes;
                    if (!ReadBinary(capture / cb_names[cb], &cb_bytes, &error)) {
                        cb_bytes.assign(16, 0);
                    }
                    append(cb_bytes, &cb_offsets[cb], &cb_sizes[cb]);
                }
                if (bundle_bytes.empty()) bundle_bytes.resize(64, 0);
                while (bundle_bytes.size() % 256 != 0) bundle_bytes.push_back(0);
                bundle_width = (std::min)(
                    static_cast<unsigned>(bundle_bytes.size()), 16384u);
                bundle_height =
                    (static_cast<unsigned>(bundle_bytes.size()) + bundle_width - 1) /
                    bundle_width;
                const size_t texels =
                    static_cast<size_t>(bundle_width) * bundle_height;
                bundle_bytes.resize(texels, 0);
            }
            D3D11_TEXTURE2D_DESC bundle_desc{};
            bundle_desc.Width = bundle_width;
            bundle_desc.Height = bundle_height;
            bundle_desc.MipLevels = 1;
            bundle_desc.ArraySize = 1;
            bundle_desc.Format = DXGI_FORMAT_R8_UINT;
            bundle_desc.SampleDesc.Count = 1;
            bundle_desc.Usage = D3D11_USAGE_DEFAULT;
            bundle_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            bundle_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                                    D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
            hr = device->CreateTexture2D(&bundle_desc, nullptr,
                                         bundle_texture.GetAddressOf());
            if (!Check(hr, "CreateTexture2D (bundle)", &error)) {
                result.outcome = "setup-failed";
                result.error = error;
                return result;
            }
            ComPtr<IDXGIResource1> bundle_resource;
            hr = bundle_texture.As(&bundle_resource);
            if (!Check(hr, "IDXGIResource1 query (bundle)", &error) ||
                FAILED(bundle_resource->CreateSharedHandle(
                    nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                    nullptr, &bundle_guard.handle))) {
                result.outcome = "setup-failed";
                result.error = error.empty() ? "bundle shared handle failed" : error;
                return result;
            }
            ComPtr<IDXGIKeyedMutex> bundle_mutex;
            hr = bundle_texture.As(&bundle_mutex);
            if (!Check(hr, "IDXGIKeyedMutex query (bundle)", &error) ||
                bundle_mutex->AcquireSync(0, 5000) != S_OK) {
                result.outcome = "failed";
                result.error = error.empty() ? "bundle AcquireSync failed" : error;
                return result;
            }
            context->UpdateSubresource(bundle_texture.Get(), 0, nullptr,
                                       bundle_bytes.data(), bundle_desc.Width, 0);
            if (FAILED(bundle_mutex->ReleaseSync(1))) {
                result.outcome = "failed";
                result.error = "bundle ReleaseSync failed";
                return result;
            }
        }
        char depth_message[512] = {};
        int status = 0;
        if (depth_reference) {
            status = helper.live_depth_reference(
                capture_dir.c_str(), handle, flag_guard.handle,
                before_guard.handle, depth_handle, reference_guard.handle,
                bundle_guard.handle, bundle_width, bundle_height, vb_offsets,
                vb_sizes, vb_strides, ib_offset, ib_size, cb_offsets, cb_sizes,
                result.width, result.height, result.dxgi_format, luid, 1,
                depth_message, sizeof(depth_message));
        } else {
            status = helper.live_depth(
                capture_dir.c_str(), handle, flag_guard.handle,
                before_guard.handle, depth_handle, result.width, result.height,
                result.dxgi_format, luid, 1, expected.values, depth_message,
                sizeof(depth_message));
        }
        if (status == 0) {
            result.outcome = "failed";
            result.error = depth_message[0] != '\0' ? depth_message
                                                    : "live depth replay failed";
            return result;
        }

        ComPtr<IDXGIKeyedMutex> color_mutex;
        hr = shared_texture.As(&color_mutex);
        if (!Check(hr, "IDXGIKeyedMutex query (depth color)", &error)) {
            result.outcome = "failed";
            result.error = error;
            return result;
        }
        hr = color_mutex->AcquireSync(1, 5000);
        if (hr != S_OK && hr != WAIT_ABANDONED) {
            result.outcome = "failed";
            result.error = "depth color AcquireSync failed (" + HrString(hr) + ")";
            return result;
        }
        D3D11_TEXTURE2D_DESC staging_desc = desc;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_desc.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> staging;
        hr = device->CreateTexture2D(&staging_desc, nullptr,
                                     staging.GetAddressOf());
        bool read_ok = Check(hr, "CreateTexture2D (depth staging)", &error);
        if (read_ok) {
            context->CopyResource(staging.Get(), shared_texture.Get());
            context->Flush();
            D3D11_MAPPED_SUBRESOURCE mapped{};
            hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
            read_ok = Check(hr, "Map staging texture (depth)", &error);
            if (read_ok) {
                result.reference_match = CompareReference(
                    mapped, reference, result.width, result.height,
                    &result.mismatched_bytes, &result.max_delta);
                context->Unmap(staging.Get(), 0);
            }
        }
        const bool color_release_ok = SUCCEEDED(color_mutex->ReleaseSync(0));
        if (!read_ok || !color_release_ok) {
            result.outcome = "failed";
            if (result.error.empty()) result.error = "depth color readback failed";
            return result;
        }

        ComPtr<IDXGIKeyedMutex> flag_mutex;
        hr = flag_texture.As(&flag_mutex);
        if (!Check(hr, "IDXGIKeyedMutex query (depth flag)", &error)) {
            result.outcome = "failed";
            result.error = error;
            return result;
        }
        hr = flag_mutex->AcquireSync(1, 5000);
        if (hr != S_OK && hr != WAIT_ABANDONED) {
            result.outcome = "failed";
            result.error = "depth flag AcquireSync failed (" + HrString(hr) + ")";
            return result;
        }
        uint32_t flag_value = 0;
        D3D11_TEXTURE2D_DESC flag_staging_desc = flag_desc;
        flag_staging_desc.Usage = D3D11_USAGE_STAGING;
        flag_staging_desc.BindFlags = 0;
        flag_staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        flag_staging_desc.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> flag_staging;
        hr = device->CreateTexture2D(&flag_staging_desc, nullptr,
                                     flag_staging.GetAddressOf());
        bool flag_ok = Check(hr, "CreateTexture2D (depth flag staging)", &error);
        if (flag_ok) {
            context->CopyResource(flag_staging.Get(), flag_texture.Get());
            context->Flush();
            D3D11_MAPPED_SUBRESOURCE mapped{};
            hr = context->Map(flag_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
            flag_ok = Check(hr, "Map flag staging (depth)", &error);
            if (flag_ok) {
                flag_value = *static_cast<const uint8_t*>(mapped.pData);
                context->Unmap(flag_staging.Get(), 0);
            }
        }
        const bool flag_release_ok = SUCCEEDED(flag_mutex->ReleaseSync(0));
        if (!flag_ok || !flag_release_ok) {
            result.outcome = "failed";
            if (result.error.empty()) result.error = "depth flag readback failed";
            return result;
        }
        result.flag_match = flag_value == 1;
        result.success = result.reference_match && result.flag_match;
        result.outcome = result.success ? "validated" : "failed";
        if (!result.success && result.error.empty()) {
            result.error = result.reference_match
                               ? "depth live flag was not set"
                               : "depth live color did not match the capture";
        }
        return result;
    }

    if (flag_test) {
        const vultra::translate::GpuChecksum expected =
            vultra::translate::ComputeGpuChecksum(reference.data(), reference.size());
        ComPtr<IDXGIKeyedMutex> color_mutex;
        ComPtr<IDXGIKeyedMutex> flag_mutex;
        hr = shared_texture.As(&color_mutex);
        if (!Check(hr, "IDXGIKeyedMutex query (color)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        hr = flag_texture.As(&flag_mutex);
        if (!Check(hr, "IDXGIKeyedMutex query (flag)", &error)) {
            result.outcome = "setup-failed";
            result.error = error;
            return result;
        }
        const auto release_color = [&]() -> bool {
            HRESULT acquire = color_mutex->AcquireSync(1, 5000);
            if (acquire != S_OK && acquire != WAIT_ABANDONED) {
                result.error = "color AcquireSync failed (" + HrString(acquire) + ")";
                return false;
            }
            if (FAILED(color_mutex->ReleaseSync(0))) {
                result.error = "color ReleaseSync failed";
                return false;
            }
            return true;
        };
        const auto read_flag = [&](uint32_t* value) -> bool {
            HRESULT acquire = flag_mutex->AcquireSync(1, 5000);
            if (acquire != S_OK && acquire != WAIT_ABANDONED) {
                result.error = "flag AcquireSync failed (" + HrString(acquire) + ")";
                return false;
            }
            D3D11_TEXTURE2D_DESC staging_desc = flag_desc;
            staging_desc.Usage = D3D11_USAGE_STAGING;
            staging_desc.BindFlags = 0;
            staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging_desc.MiscFlags = 0;
            ComPtr<ID3D11Texture2D> staging;
            HRESULT create = device->CreateTexture2D(
                &staging_desc, nullptr, staging.GetAddressOf());
            bool ok = Check(create, "CreateTexture2D (flag staging)", &result.error);
            if (ok) {
                context->CopyResource(staging.Get(), flag_texture.Get());
                context->Flush();
                D3D11_MAPPED_SUBRESOURCE mapped{};
                HRESULT map =
                    context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
                ok = Check(map, "Map flag staging", &result.error);
                if (ok) {
                    *value = *static_cast<const uint8_t*>(mapped.pData);
                    context->Unmap(staging.Get(), 0);
                }
            }
            if (FAILED(flag_mutex->ReleaseSync(0))) {
                result.error = "flag ReleaseSync failed";
                return false;
            }
            return ok;
        };

        char flag_message[512] = {};
        const int match_status = helper.shared_flagged(
            capture_dir.c_str(), handle, flag_guard.handle, result.width, result.height,
            result.dxgi_format, luid, 1, 1, expected.values, flag_message,
            sizeof(flag_message));
        if (match_status == 0) {
            result.outcome = "failed";
            result.error = flag_message[0] != '\0'
                               ? flag_message
                               : "flagged helper match render failed";
            return result;
        }
        if (!release_color() || !read_flag(&result.flag_match_value)) {
            result.outcome = "failed";
            return result;
        }
        result.flag_match = result.flag_match_value == 1;

        vultra::translate::GpuChecksum wrong = expected;
        wrong.values[0] ^= 1u;
        const int mismatch_status = helper.shared_flagged(
            capture_dir.c_str(), handle, flag_guard.handle, result.width, result.height,
            result.dxgi_format, luid, 1, 1, wrong.values, flag_message,
            sizeof(flag_message));
        if (mismatch_status == 0) {
            result.outcome = "failed";
            result.error = flag_message[0] != '\0'
                               ? flag_message
                               : "flagged helper mismatch render failed";
            return result;
        }
        if (!release_color() || !read_flag(&result.flag_mismatch_value)) {
            result.outcome = "failed";
            return result;
        }
        result.flag_mismatch_detected = result.flag_mismatch_value == 0;

        // Same draw, but the pre-draw image comes from a shared before
        // texture instead of rtv_before.bin.
        if (helper.live_before != nullptr) {
            result.live_before_ran = true;
            std::vector<uint8_t> before_pixels;
            if (!ReadBinary(capture / "rtv_before.bin", &before_pixels, &error) ||
                before_pixels.size() != static_cast<size_t>(result.width) *
                                            result.height * 4) {
                result.outcome = "setup-failed";
                result.error = error.empty() ? "rtv_before.bin size mismatch" : error;
                return result;
            }
            D3D11_TEXTURE2D_DESC before_desc = desc;
            ComPtr<ID3D11Texture2D> before_texture;
            hr = device->CreateTexture2D(&before_desc, nullptr,
                                         before_texture.GetAddressOf());
            if (!Check(hr, "CreateTexture2D (live before)", &error)) {
                result.outcome = "setup-failed";
                result.error = error;
                return result;
            }
            ComPtr<IDXGIResource1> before_resource;
            hr = before_texture.As(&before_resource);
            if (!Check(hr, "IDXGIResource1 query (live before)", &error)) {
                result.outcome = "setup-failed";
                result.error = error;
                return result;
            }
            HANDLE before_handle = nullptr;
            hr = before_resource->CreateSharedHandle(
                nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                nullptr, &before_handle);
            if (!Check(hr, "CreateSharedHandle (live before)", &error) ||
                before_handle == nullptr) {
                result.outcome = "setup-failed";
                result.error = error.empty()
                                   ? "CreateSharedHandle (live before) failed"
                                   : error;
                return result;
            }
            HandleGuard before_guard{before_handle};
            ComPtr<IDXGIKeyedMutex> before_mutex;
            hr = before_texture.As(&before_mutex);
            if (!Check(hr, "IDXGIKeyedMutex query (live before)", &error) ||
                before_mutex->AcquireSync(0, 5000) != S_OK) {
                result.outcome = "failed";
                result.error = "before AcquireSync failed";
                return result;
            }
            context->UpdateSubresource(before_texture.Get(), 0, nullptr,
                                       before_pixels.data(), result.width * 4, 0);
            if (FAILED(before_mutex->ReleaseSync(1))) {
                result.outcome = "failed";
                result.error = "before ReleaseSync failed";
                return result;
            }
            const int live_before_status = helper.live_before(
                capture_dir.c_str(), handle, flag_guard.handle, before_handle,
                result.width, result.height, result.dxgi_format, luid, 1, 1,
                expected.values, flag_message, sizeof(flag_message));
            if (live_before_status == 0) {
                result.outcome = "failed";
                result.error = flag_message[0] != '\0'
                                   ? flag_message
                                   : "live-before helper render failed";
                return result;
            }
            if (!release_color() || !read_flag(&result.live_before_flag_value)) {
                result.outcome = "failed";
                return result;
            }
            result.live_before_match = result.live_before_flag_value == 1;

            // Ping-pong chain: the shared color texture now holds this draw's
            // output, so use it as the before image of the next captured draw
            // and render that into the (free) before texture.
            if (!chain_capture_dir.empty()) {
                std::vector<uint8_t> chain_reference;
                if (!ReadBinary(std::filesystem::path(chain_capture_dir) /
                                    "rtv_after.bin",
                                &chain_reference, &error) ||
                    chain_reference.size() != static_cast<size_t>(result.width) *
                                                 result.height * 4) {
                    result.outcome = "setup-failed";
                    result.error = error.empty() ? "chain rtv_after.bin size mismatch"
                                                 : error;
                    return result;
                }
                const vultra::translate::GpuChecksum chain_expected =
                    vultra::translate::ComputeGpuChecksum(chain_reference.data(),
                                                         chain_reference.size());
                // Dedicated chain output so no texture changes role.
                D3D11_TEXTURE2D_DESC chain_desc = desc;
                ComPtr<ID3D11Texture2D> chain_texture;
                hr = device->CreateTexture2D(&chain_desc, nullptr,
                                             chain_texture.GetAddressOf());
                if (!Check(hr, "CreateTexture2D (chain output)", &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                ComPtr<IDXGIResource1> chain_resource;
                hr = chain_texture.As(&chain_resource);
                if (!Check(hr, "IDXGIResource1 query (chain output)", &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                HANDLE chain_handle = nullptr;
                hr = chain_resource->CreateSharedHandle(
                    nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                    nullptr, &chain_handle);
                if (!Check(hr, "CreateSharedHandle (chain output)", &error) ||
                    chain_handle == nullptr) {
                    result.outcome = "setup-failed";
                    result.error = error.empty()
                                       ? "CreateSharedHandle (chain output) failed"
                                       : error;
                    return result;
                }
                HandleGuard chain_guard{chain_handle};
                std::vector<uint8_t> chain_host_image;
                // Fresh flag texture: the flag is the only shared object the
                // two live_before calls would otherwise share.
                ComPtr<ID3D11Texture2D> chain_flag_texture;
                hr = device->CreateTexture2D(&flag_desc, nullptr,
                                             chain_flag_texture.GetAddressOf());
                if (!Check(hr, "CreateTexture2D (chain flag)", &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                ComPtr<IDXGIResource1> chain_flag_resource;
                hr = chain_flag_texture.As(&chain_flag_resource);
                if (!Check(hr, "IDXGIResource1 query (chain flag)", &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                HANDLE chain_flag_handle = nullptr;
                hr = chain_flag_resource->CreateSharedHandle(
                    nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                    nullptr, &chain_flag_handle);
                if (!Check(hr, "CreateSharedHandle (chain flag)", &error) ||
                    chain_flag_handle == nullptr) {
                    result.outcome = "setup-failed";
                    result.error = error.empty() ? "CreateSharedHandle (chain flag) failed"
                                                 : error;
                    return result;
                }
                HandleGuard chain_flag_guard{chain_flag_handle};
                ComPtr<IDXGIKeyedMutex> chain_flag_mutex;
                hr = chain_flag_texture.As(&chain_flag_mutex);
                if (!Check(hr, "IDXGIKeyedMutex query (chain flag)", &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                const auto read_chain_flag = [&](uint32_t* value) -> bool {
                    const HRESULT acquire = chain_flag_mutex->AcquireSync(1, 5000);
                    if (acquire != S_OK && acquire != WAIT_ABANDONED) {
                        result.error = "chain flag AcquireSync failed";
                        return false;
                    }
                    D3D11_TEXTURE2D_DESC staging_desc = flag_desc;
                    staging_desc.Usage = D3D11_USAGE_STAGING;
                    staging_desc.BindFlags = 0;
                    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    staging_desc.MiscFlags = 0;
                    ComPtr<ID3D11Texture2D> staging;
                    bool ok = Check(device->CreateTexture2D(
                                        &staging_desc, nullptr, staging.GetAddressOf()),
                                    "CreateTexture2D (chain flag staging)", &result.error);
                    if (ok) {
                        context->CopyResource(staging.Get(), chain_flag_texture.Get());
                        context->Flush();
                        D3D11_MAPPED_SUBRESOURCE mapped{};
                        ok = Check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0,
                                                &mapped),
                                   "Map chain flag staging", &result.error);
                        if (ok) {
                            *value = *static_cast<const uint8_t*>(mapped.pData);
                            context->Unmap(staging.Get(), 0);
                        }
                    }
                    if (FAILED(chain_flag_mutex->ReleaseSync(0))) {
                        result.error = "chain flag ReleaseSync failed";
                        return false;
                    }
                    return ok;
                };
                // The chain input is a fresh copy of the previous output, so it
                // has never been used as a color attachment.
                D3D11_TEXTURE2D_DESC chain_before_desc = desc;
                ComPtr<ID3D11Texture2D> chain_before_texture;
                hr = device->CreateTexture2D(&chain_before_desc, nullptr,
                                             chain_before_texture.GetAddressOf());
                if (!Check(hr, "CreateTexture2D (chain input)", &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                // A keyed-mutex resource must be acquired before D3D touches it.
                // The helper may leave the mutex at key 0 or 1; take whichever
                // is available and record it.
                UINT acquired_key = 0xFFFFFFFFu;
                HRESULT acquire = color_mutex->AcquireSync(0, 5000);
                if (acquire == S_OK) {
                    acquired_key = 0;
                } else {
                    acquire = color_mutex->AcquireSync(1, 5000);
                    if (acquire == S_OK) acquired_key = 1;
                }
                result.chain_acquired_key = acquired_key;
                if (acquired_key != 0xFFFFFFFFu) {
                    // The destination mutex must be held by the copy's owner too.
                    ComPtr<IDXGIKeyedMutex> chain_copy_mutex;
                    hr = chain_before_texture.As(&chain_copy_mutex);
                    const bool destination_acquired =
                        SUCCEEDED(hr) && chain_copy_mutex != nullptr &&
                        chain_copy_mutex->AcquireSync(0, 5000) == S_OK;
                    if (destination_acquired) {
                        context->CopyResource(chain_before_texture.Get(),
                                              shared_texture.Get());
                        context->Flush();
                        chain_copy_mutex->ReleaseSync(0);
                    }
                    color_mutex->ReleaseSync(acquired_key);
                }
                // The helper reads the shared allocation from another API, so the
                // D3D copy must be complete before the keyed mutex is handed over.
                {
                    D3D11_QUERY_DESC event_desc{D3D11_QUERY_EVENT, 0};
                    ComPtr<ID3D11Query> event_query;
                    if (SUCCEEDED(device->CreateQuery(&event_desc,
                                                     event_query.GetAddressOf()))) {
                        context->End(event_query.Get());
                        while (context->GetData(event_query.Get(), nullptr, 0, 0) ==
                               S_FALSE) {
                        }
                    }
                }
                ComPtr<IDXGIResource1> chain_before_resource;
                hr = chain_before_texture.As(&chain_before_resource);
                if (!Check(hr, "IDXGIResource1 query (chain input)", &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                HANDLE chain_before_handle = nullptr;
                hr = chain_before_resource->CreateSharedHandle(
                    nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                    nullptr, &chain_before_handle);
                if (!Check(hr, "CreateSharedHandle (chain input)", &error) ||
                    chain_before_handle == nullptr) {
                    result.outcome = "setup-failed";
                    result.error = error.empty()
                                       ? "CreateSharedHandle (chain input) failed"
                                       : error;
                    return result;
                }
                HandleGuard chain_before_guard{chain_before_handle};
                ComPtr<IDXGIKeyedMutex> chain_before_mutex;
                hr = chain_before_texture.As(&chain_before_mutex);
                if (!Check(hr, "IDXGIKeyedMutex query (chain input)", &error)) {
                    result.outcome = "setup-failed";
                    result.error = error;
                    return result;
                }
                {
                    // The copied before image must equal the next draw's
                    // captured before image (not its after).
                    std::vector<uint8_t> chain_before_reference;
                    if (!ReadBinary(std::filesystem::path(chain_capture_dir) /
                                        "rtv_before.bin",
                                    &chain_before_reference, &error) ||
                        chain_before_reference.size() != chain_reference.size()) {
                        result.outcome = "setup-failed";
                        result.error = "chain rtv_before.bin size mismatch";
                        return result;
                    }
                    if (chain_before_reference.size() !=
                        static_cast<size_t>(result.width) * result.height * 4) {
                        result.chain_error = "reference extent does not match " +
                                             std::to_string(result.width) + "x" +
                                             std::to_string(result.height) +
                                             " (reference bytes=" +
                                             std::to_string(chain_before_reference.size()) +
                                             ")";
                    }
                    D3D11_TEXTURE2D_DESC input_staging_desc = chain_before_desc;
                    input_staging_desc.Format =
                        result.dxgi_format == 29 ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                                                 : DXGI_FORMAT_R8G8B8A8_UNORM;
                    input_staging_desc.Usage = D3D11_USAGE_STAGING;
                    input_staging_desc.BindFlags = 0;
                    input_staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    input_staging_desc.MiscFlags = 0;
                    const auto read_and_compare =
                        [&](ID3D11Texture2D* source, IDXGIKeyedMutex* source_mutex,
                            UINT source_key, uint64_t* mismatches_out,
                            uint32_t* matching_out) {
                            if (source_mutex != nullptr &&
                                source_mutex->AcquireSync(source_key, 5000) != S_OK) {
                                return;
                            }
                            ComPtr<ID3D11Texture2D> input_staging;
                            if (FAILED(device->CreateTexture2D(
                                    &input_staging_desc, nullptr,
                                    input_staging.GetAddressOf()))) {
                                return;
                            }
                            context->CopyResource(input_staging.Get(), source);
                            D3D11_MAPPED_SUBRESOURCE mapped{};
                            if (FAILED(context->Map(input_staging.Get(), 0,
                                                    D3D11_MAP_READ, 0, &mapped))) {
                                return;
                            }
                            const size_t row_bytes = static_cast<size_t>(result.width) * 4;
                            uint32_t matching = 0;
                            uint64_t mismatches = 0;
                            for (uint32_t y = 0; y < result.height; ++y) {
                                const auto* row =
                                    static_cast<const uint8_t*>(mapped.pData) +
                                    static_cast<size_t>(y) * mapped.RowPitch;
                                const auto* expected_row =
                                    chain_before_reference.data() +
                                    static_cast<size_t>(y) * row_bytes;
                                if (std::memcmp(row, expected_row, row_bytes) == 0) {
                                    ++matching;
                                }
                                for (size_t x = 0; x < row_bytes; ++x) {
                                    if (row[x] != expected_row[x]) ++mismatches;
                                }
                            }
                            context->Unmap(input_staging.Get(), 0);
                            if (source_mutex != nullptr) {
                                source_mutex->ReleaseSync(source_key);
                            }
                            *mismatches_out = mismatches;
                            *matching_out = matching;
                        };
                    read_and_compare(shared_texture.Get(), color_mutex.Get(), 0,
                                     &result.chain_source_mismatched_bytes,
                                     &result.chain_source_matching_rows);
                    // Host-memory intermediate: read A to the CPU, upload it into
                    // a fresh texture E and compare E with the same reference.
                    {
                        std::vector<uint8_t>& host_image = chain_host_image;
                        if (color_mutex->AcquireSync(0, 5000) == S_OK) {
                            D3D11_TEXTURE2D_DESC host_staging_desc = chain_before_desc;
                            host_staging_desc.Format =
                                result.dxgi_format == 29
                                    ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                                    : DXGI_FORMAT_R8G8B8A8_UNORM;
                            host_staging_desc.Usage = D3D11_USAGE_STAGING;
                            host_staging_desc.BindFlags = 0;
                            host_staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                            host_staging_desc.MiscFlags = 0;
                            ComPtr<ID3D11Texture2D> host_staging;
                            if (SUCCEEDED(device->CreateTexture2D(
                                    &host_staging_desc, nullptr,
                                    host_staging.GetAddressOf()))) {
                                context->CopyResource(host_staging.Get(),
                                                      shared_texture.Get());
                                D3D11_MAPPED_SUBRESOURCE mapped{};
                                if (SUCCEEDED(context->Map(host_staging.Get(), 0,
                                                           D3D11_MAP_READ, 0,
                                                           &mapped))) {
                                    const size_t row_bytes =
                                        static_cast<size_t>(result.width) * 4;
                                    host_image.resize(row_bytes * result.height);
                                    for (uint32_t y = 0; y < result.height; ++y) {
                                        std::memcpy(
                                            host_image.data() + y * row_bytes,
                                            static_cast<const uint8_t*>(mapped.pData) +
                                                static_cast<size_t>(y) *
                                                    mapped.RowPitch,
                                            row_bytes);
                                    }
                                    context->Unmap(host_staging.Get(), 0);
                                }
                            }
                            color_mutex->ReleaseSync(0);
                        }
                        if (!host_image.empty()) {
                            D3D11_TEXTURE2D_DESC host_desc = chain_before_desc;
                            // No shared/keyed-mutex flags: UpdateSubresource
                            // would otherwise silently fail without the mutex.
                            host_desc.MiscFlags = 0;
                            host_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                            ComPtr<ID3D11Texture2D> host_texture;
                            if (SUCCEEDED(device->CreateTexture2D(
                                    &host_desc, nullptr,
                                    host_texture.GetAddressOf()))) {
                                context->UpdateSubresource(
                                    host_texture.Get(), 0, nullptr,
                                    host_image.data(), result.width * 4, 0);
                                context->Flush();
                                read_and_compare(host_texture.Get(), nullptr, 0,
                                                 &result.chain_host_mismatched_bytes,
                                                 &result.chain_host_matching_rows);
                            }
                        }
                    }
                    read_and_compare(chain_before_texture.Get(),
                                     chain_before_mutex.Get(), 0,
                                     &result.chain_input_mismatched_bytes,
                                     &result.chain_input_matching_rows);
                }
                // Inputs are handed to the helper at key 1, as in the single case.
                if (chain_before_mutex->AcquireSync(0, 5000) == S_OK) {
                    chain_before_mutex->ReleaseSync(1);
                }
                result.chain_ran = true;
                const int chain_status = helper.live_before(
                    chain_capture_dir.c_str(), chain_handle, chain_flag_handle,
                    chain_before_handle, result.width, result.height,
                    result.dxgi_format, luid, 1, 1, chain_expected.values,
                    flag_message, sizeof(flag_message));
                if (chain_status == 0) {
                    result.chain_error = flag_message;
                } else if (!read_chain_flag(&result.chain_flag_value)) {
                    result.chain_error = "could not read the chain flag";
                } else {
                    result.chain_match = result.chain_flag_value == 1;
                }
                // Second hop: the first hop's output texture is the before
                // input of the next draw, so the chain is N -> N+1 -> N+2.
                if (!chain2_capture_dir.empty() && result.chain_match) {
                    std::vector<uint8_t> chain2_reference;
                    if (!ReadBinary(std::filesystem::path(chain2_capture_dir) /
                                        "rtv_after.bin",
                                    &chain2_reference, &error) ||
                        chain2_reference.size() != chain_reference.size()) {
                        result.outcome = "setup-failed";
                        result.error = "chain2 rtv_after.bin size mismatch";
                        return result;
                    }
                    const vultra::translate::GpuChecksum chain2_expected =
                        vultra::translate::ComputeGpuChecksum(
                            chain2_reference.data(), chain2_reference.size());
                    D3D11_TEXTURE2D_DESC hop2_desc = chain_desc;
                    ComPtr<ID3D11Texture2D> hop2_texture;
                    hr = device->CreateTexture2D(&hop2_desc, nullptr,
                                                 hop2_texture.GetAddressOf());
                    if (!Check(hr, "CreateTexture2D (chain2 output)", &error)) {
                        result.outcome = "setup-failed";
                        result.error = error;
                        return result;
                    }
                    ComPtr<IDXGIResource1> hop2_resource;
                    hr = hop2_texture.As(&hop2_resource);
                    HANDLE hop2_handle = nullptr;
                    if (SUCCEEDED(hr) && hop2_resource != nullptr) {
                        hop2_resource->CreateSharedHandle(
                            nullptr,
                            DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                            nullptr, &hop2_handle);
                    }
                    if (hop2_handle == nullptr) {
                        result.outcome = "setup-failed";
                        result.error = "CreateSharedHandle (chain2 output) failed";
                        return result;
                    }
                    HandleGuard hop2_guard{hop2_handle};
                    result.chain2_ran = true;
                    const int hop2_status = helper.live_before(
                        chain2_capture_dir.c_str(), hop2_handle, chain_flag_handle,
                        chain_handle, result.width, result.height,
                        result.dxgi_format, luid, 1, 1, chain2_expected.values,
                        flag_message, sizeof(flag_message));
                    if (hop2_status == 0) {
                        result.chain_error = flag_message;
                    } else if (!read_chain_flag(&result.chain2_flag_value)) {
                        result.chain_error = "could not read the chain2 flag";
                    } else {
                        result.chain2_match = result.chain2_flag_value == 1;
                    }
                    // Third hop, continuing from hop 2's output.
                    if (result.chain2_match && !chain3_capture_dir.empty()) {
                        std::vector<uint8_t> chain3_reference;
                        if (!ReadBinary(std::filesystem::path(chain3_capture_dir) /
                                            "rtv_after.bin",
                                        &chain3_reference, &error) ||
                            chain3_reference.size() != chain_reference.size()) {
                            result.outcome = "setup-failed";
                            result.error = "chain3 rtv_after.bin size mismatch";
                            return result;
                        }
                        const auto chain3_expected =
                            vultra::translate::ComputeGpuChecksum(
                                chain3_reference.data(), chain3_reference.size());
                        D3D11_TEXTURE2D_DESC hop3_desc = chain_desc;
                        ComPtr<ID3D11Texture2D> hop3_texture;
                        hr = device->CreateTexture2D(&hop3_desc, nullptr,
                                                     hop3_texture.GetAddressOf());
                        if (!Check(hr, "CreateTexture2D (chain3 output)", &error)) {
                            result.outcome = "setup-failed";
                            result.error = error;
                            return result;
                        }
                        ComPtr<IDXGIResource1> hop3_resource;
                        hr = hop3_texture.As(&hop3_resource);
                        HANDLE hop3_handle = nullptr;
                        if (SUCCEEDED(hr) && hop3_resource != nullptr) {
                            hop3_resource->CreateSharedHandle(
                                nullptr,
                                DXGI_SHARED_RESOURCE_READ |
                                    DXGI_SHARED_RESOURCE_WRITE,
                                nullptr, &hop3_handle);
                        }
                        if (hop3_handle == nullptr) {
                            result.outcome = "setup-failed";
                            result.error = "CreateSharedHandle (chain3 output) failed";
                            return result;
                        }
                        HandleGuard hop3_guard{hop3_handle};
                        result.chain3_ran = true;
                        const int hop3_status = helper.live_before(
                            chain3_capture_dir.c_str(), hop3_handle,
                            chain_flag_handle, hop2_handle, result.width,
                            result.height, result.dxgi_format, luid, 1, 1,
                            chain3_expected.values, flag_message,
                            sizeof(flag_message));
                        if (hop3_status == 0) {
                            result.chain_error = flag_message;
                        } else if (!read_chain_flag(&result.chain3_flag_value)) {
                            result.chain_error = "could not read the chain3 flag";
                        } else {
                            result.chain3_match = result.chain3_flag_value == 1;
                        }
                        // Fourth hop, continuing from hop 3's output.
                        if (result.chain3_match && !chain4_capture_dir.empty()) {
                            std::vector<uint8_t> chain4_reference;
                            if (!ReadBinary(std::filesystem::path(chain4_capture_dir) /
                                                "rtv_after.bin",
                                            &chain4_reference, &error) ||
                                chain4_reference.size() != chain_reference.size()) {
                                result.outcome = "setup-failed";
                                result.error = "chain4 rtv_after.bin size mismatch";
                                return result;
                            }
                            const auto chain4_expected =
                                vultra::translate::ComputeGpuChecksum(
                                    chain4_reference.data(), chain4_reference.size());
                            D3D11_TEXTURE2D_DESC hop4_desc = chain_desc;
                            ComPtr<ID3D11Texture2D> hop4_texture;
                            hr = device->CreateTexture2D(&hop4_desc, nullptr,
                                                         hop4_texture.GetAddressOf());
                            if (!Check(hr, "CreateTexture2D (chain4 output)", &error)) {
                                result.outcome = "setup-failed";
                                result.error = error;
                                return result;
                            }
                            ComPtr<IDXGIResource1> hop4_resource;
                            hr = hop4_texture.As(&hop4_resource);
                            HANDLE hop4_handle = nullptr;
                            if (SUCCEEDED(hr) && hop4_resource != nullptr) {
                                hop4_resource->CreateSharedHandle(
                                    nullptr,
                                    DXGI_SHARED_RESOURCE_READ |
                                        DXGI_SHARED_RESOURCE_WRITE,
                                    nullptr, &hop4_handle);
                            }
                            if (hop4_handle == nullptr) {
                                result.outcome = "setup-failed";
                                result.error = "CreateSharedHandle (chain4 output) failed";
                                return result;
                            }
                            HandleGuard hop4_guard{hop4_handle};
                            result.chain4_ran = true;
                            const int hop4_status = helper.live_before(
                                chain4_capture_dir.c_str(), hop4_handle,
                                chain_flag_handle, hop3_handle, result.width,
                                result.height, result.dxgi_format, luid, 1, 1,
                                chain4_expected.values, flag_message,
                                sizeof(flag_message));
                            if (hop4_status == 0) {
                                result.chain_error = flag_message;
                            } else if (!read_chain_flag(&result.chain4_flag_value)) {
                                result.chain_error = "could not read the chain4 flag";
                            } else {
                                result.chain4_match = result.chain4_flag_value == 1;
                            }
                            // Fifth hop, continuing from hop 4's output.
                            if (result.chain4_match && !chain5_capture_dir.empty()) {
                                std::vector<uint8_t> chain5_reference;
                                if (!ReadBinary(
                                        std::filesystem::path(chain5_capture_dir) /
                                            "rtv_after.bin",
                                        &chain5_reference, &error) ||
                                    chain5_reference.size() != chain_reference.size()) {
                                    result.outcome = "setup-failed";
                                    result.error = "chain5 rtv_after.bin size mismatch";
                                    return result;
                                }
                                const auto chain5_expected =
                                    vultra::translate::ComputeGpuChecksum(
                                        chain5_reference.data(),
                                        chain5_reference.size());
                                D3D11_TEXTURE2D_DESC hop5_desc = chain_desc;
                                ComPtr<ID3D11Texture2D> hop5_texture;
                                hr = device->CreateTexture2D(
                                    &hop5_desc, nullptr, hop5_texture.GetAddressOf());
                                if (!Check(hr, "CreateTexture2D (chain5 output)",
                                           &error)) {
                                    result.outcome = "setup-failed";
                                    result.error = error;
                                    return result;
                                }
                                ComPtr<IDXGIResource1> hop5_resource;
                                hr = hop5_texture.As(&hop5_resource);
                                HANDLE hop5_handle = nullptr;
                                if (SUCCEEDED(hr) && hop5_resource != nullptr) {
                                    hop5_resource->CreateSharedHandle(
                                        nullptr,
                                        DXGI_SHARED_RESOURCE_READ |
                                            DXGI_SHARED_RESOURCE_WRITE,
                                        nullptr, &hop5_handle);
                                }
                                if (hop5_handle == nullptr) {
                                    result.outcome = "setup-failed";
                                    result.error =
                                        "CreateSharedHandle (chain5 output) failed";
                                    return result;
                                }
                                HandleGuard hop5_guard{hop5_handle};
                                result.chain5_ran = true;
                                const int hop5_status = helper.live_before(
                                    chain5_capture_dir.c_str(), hop5_handle,
                                    chain_flag_handle, hop4_handle, result.width,
                                    result.height, result.dxgi_format, luid, 1, 1,
                                    chain5_expected.values, flag_message,
                                    sizeof(flag_message));
                                if (hop5_status == 0) {
                                    result.chain_error = flag_message;
                                } else if (!read_chain_flag(&result.chain5_flag_value)) {
                                    result.chain_error =
                                        "could not read the chain5 flag";
                                } else {
                                    result.chain5_match =
                                        result.chain5_flag_value == 1;
                                }
                            }
                        }
                    }
                }
                // Read the chain output back to measure the delta against the
                // next draw's captured reference.
                ComPtr<IDXGIKeyedMutex> chain_mutex;
                hr = chain_texture.As(&chain_mutex);
                UINT chain_read_key = 0xFFFFFFFFu;
                if (SUCCEEDED(hr) && chain_mutex != nullptr) {
                    if (chain_mutex->AcquireSync(1, 5000) == S_OK) {
                        chain_read_key = 1;
                    } else if (chain_mutex->AcquireSync(0, 5000) == S_OK) {
                        chain_read_key = 0;
                    }
                }
                if (chain_read_key != 0xFFFFFFFFu) {
                    D3D11_TEXTURE2D_DESC chain_staging_desc = chain_desc;
                    chain_staging_desc.Usage = D3D11_USAGE_STAGING;
                    chain_staging_desc.BindFlags = 0;
                    chain_staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    chain_staging_desc.MiscFlags = 0;
                    ComPtr<ID3D11Texture2D> chain_staging;
                    if (SUCCEEDED(device->CreateTexture2D(
                            &chain_staging_desc, nullptr, chain_staging.GetAddressOf()))) {
                        context->CopyResource(chain_staging.Get(), chain_texture.Get());
                        D3D11_MAPPED_SUBRESOURCE mapped{};
                        if (SUCCEEDED(context->Map(chain_staging.Get(), 0,
                                                   D3D11_MAP_READ, 0, &mapped))) {
                            uint32_t max_delta = 0;
                            uint64_t mismatches = 0;
                            uint32_t matching_rows = 0;
                            uint32_t flipped_rows = 0;
                            uint32_t nonzero_rows = 0;
                            const size_t row_bytes =
                                static_cast<size_t>(result.width) * 4;
                            for (uint32_t y = 0; y < result.height; ++y) {
                                const auto* row =
                                    static_cast<const uint8_t*>(mapped.pData) +
                                    static_cast<size_t>(y) * mapped.RowPitch;
                                const auto* expected_row =
                                    chain_reference.data() +
                                    static_cast<size_t>(y) * row_bytes;
                                const auto* flipped_row =
                                    chain_reference.data() +
                                    static_cast<size_t>(result.height - 1 - y) *
                                        row_bytes;
                                if (std::memcmp(row, expected_row, row_bytes) == 0) {
                                    ++matching_rows;
                                }
                                if (std::memcmp(row, flipped_row, row_bytes) == 0) {
                                    ++flipped_rows;
                                }
                                bool nonzero = false;
                                for (size_t x = 0; x < row_bytes; ++x) {
                                    const uint32_t difference = static_cast<uint32_t>(
                                        std::abs(static_cast<int>(row[x]) -
                                                 static_cast<int>(expected_row[x])));
                                    max_delta = (std::max)(max_delta, difference);
                                    if (row[x] != expected_row[x]) ++mismatches;
                                    if (row[x] != 0) nonzero = true;
                                }
                                if (nonzero) ++nonzero_rows;
                            }
                            context->Unmap(chain_staging.Get(), 0);
                            result.chain_max_delta = max_delta;
                            result.chain_mismatched_bytes = mismatches;
                            result.chain_matching_rows = matching_rows;
                            result.chain_flipped_rows = flipped_rows;
                            result.chain_nonzero_rows = nonzero_rows;
                        }
                    }
                    chain_mutex->ReleaseSync(chain_read_key);


                // Cross-GPU half: the host intermediate goes to a second
                // D3D11 device on another adapter, which the helper then
                // renders on.
                // The cross-GPU case renders the first chain draw's output on the
                // other adapter; a second hop there continues from that output.
                if (second_gpu_index >= 0 && !chain_host_image.empty()) {
                    ComPtr<IDXGIAdapter1> second_adapter;
                    if (SUCCEEDED(factory->EnumAdapters1(
                            static_cast<UINT>(second_gpu_index), &second_adapter)) &&
                        second_adapter != nullptr) {
                        DXGI_ADAPTER_DESC1 second_desc{};
                        second_adapter->GetDesc1(&second_desc);
                        result.cross_gpu_name =
                            platform::Utf8FromWide(second_desc.Description);
                        uint64_t second_luid = 0;
                        std::memcpy(&second_luid, &second_desc.AdapterLuid,
                                    sizeof(second_luid));
                        ComPtr<ID3D11Device> second_device;
                        ComPtr<ID3D11DeviceContext> second_context;
                        D3D_FEATURE_LEVEL second_level = D3D_FEATURE_LEVEL_11_0;
                        if (SUCCEEDED(d3d11.create(
                                second_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN,
                                nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                static_cast<UINT>(std::size(levels)),
                                D3D11_SDK_VERSION, second_device.GetAddressOf(),
                                &second_level, second_context.GetAddressOf()))) {
                            result.cross_ran = true;
                            D3D11_TEXTURE2D_DESC second_desc_texture =
                                chain_before_desc;
                            ComPtr<ID3D11Texture2D> second_before;
                            HRESULT second_hr = second_device->CreateTexture2D(
                                &second_desc_texture, nullptr,
                                second_before.GetAddressOf());
                            if (FAILED(second_hr)) {
                                result.cross_error = "second before texture";
                            } else {
                                ComPtr<IDXGIKeyedMutex> second_before_mutex;
                                second_before.As(&second_before_mutex);
                                // Keyed-mutex textures must be held while D3D
                                // writes them (see T-495).
                                if (second_before_mutex != nullptr &&
                                    second_before_mutex->AcquireSync(0, 5000) == S_OK) {
                                    second_context->UpdateSubresource(
                                        second_before.Get(), 0, nullptr,
                                        chain_host_image.data(), result.width * 4, 0);
                                    second_context->Flush();
                                    second_before_mutex->ReleaseSync(1);
                                }
                                ComPtr<IDXGIResource1> second_before_resource;
                                second_before.As(&second_before_resource);
                                HANDLE second_before_handle = nullptr;
                                second_before_resource->CreateSharedHandle(
                                    nullptr,
                                    DXGI_SHARED_RESOURCE_READ |
                                        DXGI_SHARED_RESOURCE_WRITE,
                                    nullptr, &second_before_handle);
                                HandleGuard second_before_guard{
                                    second_before_handle};
                                ComPtr<ID3D11Texture2D> second_color;
                                ComPtr<ID3D11Texture2D> second_flag;
                                HANDLE second_color_handle = nullptr;
                                HANDLE second_flag_handle = nullptr;
                                second_device->CreateTexture2D(
                                    &second_desc_texture, nullptr,
                                    second_color.GetAddressOf());
                                D3D11_TEXTURE2D_DESC second_flag_desc = flag_desc;
                                second_device->CreateTexture2D(
                                    &second_flag_desc, nullptr,
                                    second_flag.GetAddressOf());
                                ComPtr<IDXGIResource1> second_color_resource;
                                ComPtr<IDXGIResource1> second_flag_resource;
                                second_color.As(&second_color_resource);
                                second_flag.As(&second_flag_resource);
                                second_color_resource->CreateSharedHandle(
                                    nullptr,
                                    DXGI_SHARED_RESOURCE_READ |
                                        DXGI_SHARED_RESOURCE_WRITE,
                                    nullptr, &second_color_handle);
                                second_flag_resource->CreateSharedHandle(
                                    nullptr,
                                    DXGI_SHARED_RESOURCE_READ |
                                        DXGI_SHARED_RESOURCE_WRITE,
                                    nullptr, &second_flag_handle);
                                HandleGuard second_color_guard{second_color_handle};
                                HandleGuard second_flag_guard{second_flag_handle};
                                if (second_before_handle != nullptr &&
                                    second_color_handle != nullptr &&
                                    second_flag_handle != nullptr) {
                                    const int cross_status = helper.live_before(
                                        chain_capture_dir.c_str(),
                                        second_color_handle, second_flag_handle,
                                        second_before_handle, result.width,
                                        result.height, result.dxgi_format,
                                        second_luid, 1, 1,
                                        chain_expected.values, flag_message,
                                        sizeof(flag_message));
                                    if (cross_status == 0) {
                                        result.cross_error = flag_message;
                                    } else {
                                        ComPtr<IDXGIKeyedMutex> second_flag_mutex;
                                        second_flag.As(&second_flag_mutex);
                                        if (second_flag_mutex != nullptr &&
                                            second_flag_mutex->AcquireSync(1, 5000) ==
                                                S_OK) {
                                            D3D11_TEXTURE2D_DESC flag_staging_desc =
                                                flag_desc;
                                            flag_staging_desc.Usage =
                                                D3D11_USAGE_STAGING;
                                            flag_staging_desc.BindFlags = 0;
                                            flag_staging_desc.CPUAccessFlags =
                                                D3D11_CPU_ACCESS_READ;
                                            flag_staging_desc.MiscFlags = 0;
                                            ComPtr<ID3D11Texture2D> flag_staging;
                                            if (SUCCEEDED(second_device->CreateTexture2D(
                                                    &flag_staging_desc, nullptr,
                                                    flag_staging.GetAddressOf()))) {
                                                second_context->CopyResource(
                                                    flag_staging.Get(),
                                                    second_flag.Get());
                                                D3D11_MAPPED_SUBRESOURCE mapped{};
                                                if (SUCCEEDED(second_context->Map(
                                                        flag_staging.Get(), 0,
                                                        D3D11_MAP_READ, 0,
                                                        &mapped))) {
                                                    result.cross_flag_value =
                                                        *static_cast<const uint8_t*>(
                                                            mapped.pData);
                                                    result.cross_match =
                                                        result.cross_flag_value == 1;
                                                    second_context->Unmap(
                                                        flag_staging.Get(), 0);
                                                }
                                            }
                                            second_flag_mutex->ReleaseSync(0);
                                        }
                                    }
                                    // Second hop on the same second device: the
                                    // cross output is its before image.
                                    if (result.cross_match && !chain2_capture_dir.empty()) {
                                        std::vector<uint8_t> chain2_reference;
                                        if (ReadBinary(std::filesystem::path(chain2_capture_dir) /
                                                           "rtv_after.bin",
                                                       &chain2_reference, &error) &&
                                            chain2_reference.size() ==
                                                static_cast<size_t>(result.width) *
                                                    result.height * 4) {
                                            const auto chain2_expected =
                                                vultra::translate::ComputeGpuChecksum(
                                                    chain2_reference.data(),
                                                    chain2_reference.size());
                                            ComPtr<ID3D11Texture2D> hop2_color;
                                            ComPtr<ID3D11Texture2D> hop2_flag;
                                            HANDLE hop2_color_handle = nullptr;
                                            HANDLE hop2_flag_handle = nullptr;
                                            if (SUCCEEDED(second_device->CreateTexture2D(
                                                    &second_desc_texture, nullptr,
                                                    hop2_color.GetAddressOf())) &&
                                                SUCCEEDED(second_device->CreateTexture2D(
                                                    &second_flag_desc, nullptr,
                                                    hop2_flag.GetAddressOf()))) {
                                                ComPtr<IDXGIResource1> hop2_color_resource;
                                                ComPtr<IDXGIResource1> hop2_flag_resource;
                                                hop2_color.As(&hop2_color_resource);
                                                hop2_flag.As(&hop2_flag_resource);
                                                hop2_color_resource->CreateSharedHandle(
                                                    nullptr,
                                                    DXGI_SHARED_RESOURCE_READ |
                                                        DXGI_SHARED_RESOURCE_WRITE,
                                                    nullptr, &hop2_color_handle);
                                                hop2_flag_resource->CreateSharedHandle(
                                                    nullptr,
                                                    DXGI_SHARED_RESOURCE_READ |
                                                        DXGI_SHARED_RESOURCE_WRITE,
                                                    nullptr, &hop2_flag_handle);
                                                HandleGuard hop2_color_guard{
                                                    hop2_color_handle};
                                                HandleGuard hop2_flag_guard{
                                                    hop2_flag_handle};
                                                result.cross_chain2_ran = true;
                                                const int hop2_status = helper.live_before(
                                                    chain2_capture_dir.c_str(),
                                                    hop2_color_handle, hop2_flag_handle,
                                                    second_color_handle, result.width,
                                                    result.height, result.dxgi_format,
                                                    second_luid, 1, 1,
                                                    chain2_expected.values, flag_message,
                                                    sizeof(flag_message));
                                                if (hop2_status == 0) {
                                                    result.cross_error = flag_message;
                                                } else {
                                                    ComPtr<IDXGIKeyedMutex> hop2_flag_mutex;
                                                    hop2_flag.As(&hop2_flag_mutex);
                                                    if (hop2_flag_mutex != nullptr &&
                                                        hop2_flag_mutex->AcquireSync(1, 5000) ==
                                                            S_OK) {
                                                        D3D11_TEXTURE2D_DESC hop2_staging_desc =
                                                            flag_desc;
                                                        hop2_staging_desc.Usage =
                                                            D3D11_USAGE_STAGING;
                                                        hop2_staging_desc.BindFlags = 0;
                                                        hop2_staging_desc.CPUAccessFlags =
                                                            D3D11_CPU_ACCESS_READ;
                                                        hop2_staging_desc.MiscFlags = 0;
                                                        ComPtr<ID3D11Texture2D> hop2_staging;
                                                        if (SUCCEEDED(second_device->CreateTexture2D(
                                                                &hop2_staging_desc, nullptr,
                                                                hop2_staging.GetAddressOf()))) {
                                                            second_context->CopyResource(
                                                                hop2_staging.Get(),
                                                                hop2_flag.Get());
                                                            D3D11_MAPPED_SUBRESOURCE mapped{};
                                                            if (SUCCEEDED(second_context->Map(
                                                                    hop2_staging.Get(), 0,
                                                                    D3D11_MAP_READ, 0,
                                                                    &mapped))) {
                                                                result.cross_chain2_flag_value =
                                                                    *static_cast<const uint8_t*>(
                                                                        mapped.pData);
                                                                result.cross_chain2_match =
                                                                    result.cross_chain2_flag_value == 1;
                                                                second_context->Unmap(
                                                                    hop2_staging.Get(), 0);
                                                            }
                                                        }
                                                        hop2_flag_mutex->ReleaseSync(0);
                                                        if (result.cross_chain2_match &&
                                                            !chain3_capture_dir.empty()) {
                                                            std::vector<uint8_t> chain3_cross_reference;
                                                            if (ReadBinary(
                                                                    std::filesystem::path(chain3_capture_dir) /
                                                                        "rtv_after.bin",
                                                                    &chain3_cross_reference, &error) &&
                                                                chain3_cross_reference.size() ==
                                                                    static_cast<size_t>(result.width) *
                                                                        result.height * 4) {
                                                                const auto chain3_cross_expected =
                                                                    vultra::translate::ComputeGpuChecksum(
                                                                        chain3_cross_reference.data(),
                                                                        chain3_cross_reference.size());
                                                                ComPtr<ID3D11Texture2D> hop3_color;
                                                                ComPtr<ID3D11Texture2D> hop3_flag;
                                                                HANDLE hop3_color_handle = nullptr;
                                                                HANDLE hop3_flag_handle = nullptr;
                                                                if (SUCCEEDED(second_device->CreateTexture2D(
                                                                        &second_desc_texture, nullptr,
                                                                        hop3_color.GetAddressOf())) &&
                                                                    SUCCEEDED(second_device->CreateTexture2D(
                                                                        &second_flag_desc, nullptr,
                                                                        hop3_flag.GetAddressOf()))) {
                                                                    ComPtr<IDXGIResource1> hop3_color_resource;
                                                                    ComPtr<IDXGIResource1> hop3_flag_resource;
                                                                    hop3_color.As(&hop3_color_resource);
                                                                    hop3_flag.As(&hop3_flag_resource);
                                                                    hop3_color_resource->CreateSharedHandle(
                                                                        nullptr,
                                                                        DXGI_SHARED_RESOURCE_READ |
                                                                            DXGI_SHARED_RESOURCE_WRITE,
                                                                        nullptr, &hop3_color_handle);
                                                                    hop3_flag_resource->CreateSharedHandle(
                                                                        nullptr,
                                                                        DXGI_SHARED_RESOURCE_READ |
                                                                            DXGI_SHARED_RESOURCE_WRITE,
                                                                        nullptr, &hop3_flag_handle);
                                                                    HandleGuard hop3_color_guard{
                                                                        hop3_color_handle};
                                                                    HandleGuard hop3_flag_guard{
                                                                        hop3_flag_handle};
                                                                    result.cross_chain3_ran = true;
                                                                    const int hop3_status = helper.live_before(
                                                                        chain3_capture_dir.c_str(),
                                                                        hop3_color_handle,
                                                                        hop3_flag_handle,
                                                                        hop2_color_handle,
                                                                        result.width,
                                                                        result.height,
                                                                        result.dxgi_format,
                                                                        second_luid, 1, 1,
                                                                        chain3_cross_expected.values,
                                                                        flag_message,
                                                                        sizeof(flag_message));
                                                                    if (hop3_status == 0) {
                                                                        result.cross_error = flag_message;
                                                                    } else {
                                                                        ComPtr<IDXGIKeyedMutex> hop3_flag_mutex;
                                                                        hop3_flag.As(&hop3_flag_mutex);
                                                                        if (hop3_flag_mutex != nullptr &&
                                                                            hop3_flag_mutex->AcquireSync(1,
                                                                                                        5000) == S_OK) {
                                                                            D3D11_TEXTURE2D_DESC hop3_staging_desc =
                                                                                flag_desc;
                                                                            hop3_staging_desc.Usage =
                                                                                D3D11_USAGE_STAGING;
                                                                            hop3_staging_desc.BindFlags = 0;
                                                                            hop3_staging_desc.CPUAccessFlags =
                                                                                D3D11_CPU_ACCESS_READ;
                                                                            hop3_staging_desc.MiscFlags = 0;
                                                                            ComPtr<ID3D11Texture2D> hop3_staging;
                                                                            if (SUCCEEDED(second_device->CreateTexture2D(
                                                                                    &hop3_staging_desc,
                                                                                    nullptr,
                                                                                    hop3_staging.GetAddressOf()))) {
                                                                                second_context->CopyResource(
                                                                                    hop3_staging.Get(),
                                                                                    hop3_flag.Get());
                                                                                D3D11_MAPPED_SUBRESOURCE mapped{};
                                                                                if (SUCCEEDED(second_context->Map(
                                                                                        hop3_staging.Get(),
                                                                                        0,
                                                                                        D3D11_MAP_READ,
                                                                                        0,
                                                                                        &mapped))) {
                                                                                    result.cross_chain3_flag_value =
                                                                                        *static_cast<const uint8_t*>(
                                                                                            mapped.pData);
                                                                                    result.cross_chain3_match =
                                                                                        result.cross_chain3_flag_value ==
                                                                                        1;
                                                                                    second_context->Unmap(
                                                                                        hop3_staging.Get(),
                                                                                        0);
                                                                                }
                                                                            }
                                                                            hop3_flag_mutex->ReleaseSync(0);
                                                                            if (result.cross_chain3_match &&
                                                                                !chain4_capture_dir.empty()) {
                                                                                std::vector<uint8_t> chain4_cross_reference;
                                                                                if (ReadBinary(std::filesystem::path(chain4_capture_dir) / "rtv_after.bin", &chain4_cross_reference, &error) &&
                                                                                    chain4_cross_reference.size() == static_cast<size_t>(result.width) * result.height * 4) {
                                                                                    const auto chain4_cross_expected = vultra::translate::ComputeGpuChecksum(chain4_cross_reference.data(), chain4_cross_reference.size());
                                                                                    ComPtr<ID3D11Texture2D> hop4_color;
                                                                                    ComPtr<ID3D11Texture2D> hop4_flag;
                                                                                    HANDLE hop4_color_handle = nullptr;
                                                                                    HANDLE hop4_flag_handle = nullptr;
                                                                                    if (SUCCEEDED(second_device->CreateTexture2D(&second_desc_texture, nullptr, hop4_color.GetAddressOf())) &&
                                                                                        SUCCEEDED(second_device->CreateTexture2D(&second_flag_desc, nullptr, hop4_flag.GetAddressOf()))) {
                                                                                        ComPtr<IDXGIResource1> hop4_color_resource;
                                                                                        ComPtr<IDXGIResource1> hop4_flag_resource;
                                                                                        hop4_color.As(&hop4_color_resource);
                                                                                        hop4_flag.As(&hop4_flag_resource);
                                                                                        hop4_color_resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &hop4_color_handle);
                                                                                        hop4_flag_resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &hop4_flag_handle);
                                                                                        HandleGuard hop4_color_guard{hop4_color_handle};
                                                                                        HandleGuard hop4_flag_guard{hop4_flag_handle};
                                                                                        result.cross_chain4_ran = true;
                                                                                        const int hop4_status = helper.live_before(chain4_capture_dir.c_str(), hop4_color_handle, hop4_flag_handle, hop3_color_handle, result.width, result.height, result.dxgi_format, second_luid, 1, 1, chain4_cross_expected.values, flag_message, sizeof(flag_message));
                                                                                        if (hop4_status == 0) {
                                                                                            result.cross_error = flag_message;
                                                                                        } else {
                                                                                            ComPtr<IDXGIKeyedMutex> hop4_flag_mutex;
                                                                                            hop4_flag.As(&hop4_flag_mutex);
                                                                                            if (hop4_flag_mutex != nullptr && hop4_flag_mutex->AcquireSync(1, 5000) == S_OK) {
                                                                                                D3D11_TEXTURE2D_DESC hop4_staging_desc = flag_desc;
                                                                                                hop4_staging_desc.Usage = D3D11_USAGE_STAGING;
                                                                                                hop4_staging_desc.BindFlags = 0;
                                                                                                hop4_staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                                                                                                hop4_staging_desc.MiscFlags = 0;
                                                                                                ComPtr<ID3D11Texture2D> hop4_staging;
                                                                                                if (SUCCEEDED(second_device->CreateTexture2D(&hop4_staging_desc, nullptr, hop4_staging.GetAddressOf()))) {
                                                                                                    second_context->CopyResource(hop4_staging.Get(), hop4_flag.Get());
                                                                                                    D3D11_MAPPED_SUBRESOURCE mapped{};
                                                                                                    if (SUCCEEDED(second_context->Map(hop4_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                                                                                                        result.cross_chain4_flag_value = *static_cast<const uint8_t*>(mapped.pData);
                                                                                                        result.cross_chain4_match = result.cross_chain4_flag_value == 1;
                                                                                                        second_context->Unmap(hop4_staging.Get(), 0);
                                                                                                    }
                                                                                                }
                                                                                                hop4_flag_mutex->ReleaseSync(0);
                                                                            if (result.cross_chain4_match &&
                                                                                !chain5_capture_dir.empty()) {
                                                                                std::vector<uint8_t> chain5_cross_reference;
                                                                                if (ReadBinary(std::filesystem::path(chain5_capture_dir) / "rtv_after.bin", &chain5_cross_reference, &error) &&
                                                                                    chain5_cross_reference.size() == static_cast<size_t>(result.width) * result.height * 4) {
                                                                                    const auto chain5_cross_expected = vultra::translate::ComputeGpuChecksum(chain5_cross_reference.data(), chain5_cross_reference.size());
                                                                                    ComPtr<ID3D11Texture2D> hop5_color;
                                                                                    ComPtr<ID3D11Texture2D> hop5_flag;
                                                                                    HANDLE hop5_color_handle = nullptr;
                                                                                    HANDLE hop5_flag_handle = nullptr;
                                                                                    if (SUCCEEDED(second_device->CreateTexture2D(&second_desc_texture, nullptr, hop5_color.GetAddressOf())) &&
                                                                                        SUCCEEDED(second_device->CreateTexture2D(&second_flag_desc, nullptr, hop5_flag.GetAddressOf()))) {
                                                                                        ComPtr<IDXGIResource1> hop5_color_resource;
                                                                                        ComPtr<IDXGIResource1> hop5_flag_resource;
                                                                                        hop5_color.As(&hop5_color_resource);
                                                                                        hop5_flag.As(&hop5_flag_resource);
                                                                                        hop5_color_resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &hop5_color_handle);
                                                                                        hop5_flag_resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &hop5_flag_handle);
                                                                                        HandleGuard hop5_color_guard{hop5_color_handle};
                                                                                        HandleGuard hop5_flag_guard{hop5_flag_handle};
                                                                                        result.cross_chain5_ran = true;
                                                                                        const int hop5_status = helper.live_before(chain5_capture_dir.c_str(), hop5_color_handle, hop5_flag_handle, hop4_color_handle, result.width, result.height, result.dxgi_format, second_luid, 1, 1, chain5_cross_expected.values, flag_message, sizeof(flag_message));
                                                                                        if (hop5_status == 0) {
                                                                                            result.cross_error = flag_message;
                                                                                        } else {
                                                                                            ComPtr<IDXGIKeyedMutex> hop5_flag_mutex;
                                                                                            hop5_flag.As(&hop5_flag_mutex);
                                                                                            if (hop5_flag_mutex != nullptr && hop5_flag_mutex->AcquireSync(1, 5000) == S_OK) {
                                                                                                D3D11_TEXTURE2D_DESC hop5_staging_desc = flag_desc;
                                                                                                hop5_staging_desc.Usage = D3D11_USAGE_STAGING;
                                                                                                hop5_staging_desc.BindFlags = 0;
                                                                                                hop5_staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                                                                                                hop5_staging_desc.MiscFlags = 0;
                                                                                                ComPtr<ID3D11Texture2D> hop5_staging;
                                                                                                if (SUCCEEDED(second_device->CreateTexture2D(&hop5_staging_desc, nullptr, hop5_staging.GetAddressOf()))) {
                                                                                                    second_context->CopyResource(hop5_staging.Get(), hop5_flag.Get());
                                                                                                    D3D11_MAPPED_SUBRESOURCE mapped{};
                                                                                                    if (SUCCEEDED(second_context->Map(hop5_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                                                                                                        result.cross_chain5_flag_value = *static_cast<const uint8_t*>(mapped.pData);
                                                                                                        result.cross_chain5_match = result.cross_chain5_flag_value == 1;
                                                                                                        second_context->Unmap(hop5_staging.Get(), 0);
                                                                                                    }
                                                                                                }
                                                                                                hop5_flag_mutex->ReleaseSync(0);
                                                                                            }
                                                                                        }
                                                                                    }
                                                                                }
                                                                            }
                                                                                            }
                                                                                        }
                                                                                    }
                                                                                }
                                                                            }
                                                                        }
                                                                    }
                                                                }
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }                }
            }
        }
    }

    unsigned checksum[4] = {};
    char message[512] = {};
    const auto helper_start = std::chrono::steady_clock::now();
    const int helper_status = helper.shared_gpu(
        capture_dir.c_str(), handle, result.width, result.height, result.dxgi_format,
        luid, 1, 1, checksum, message, sizeof(message));
    result.helper_duration_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - helper_start)
            .count();
    result.validation_clean = !validation;
    if (helper.gpu_name != nullptr) {
        const char* gpu = helper.gpu_name();
        if (gpu != nullptr) result.vulkan_gpu = gpu;
    }
    if (helper.validation != nullptr) {
        result.validation_enabled = helper.validation() != 0;
    }
    if (helper.validation_errors != nullptr) {
        result.validation_error_count = helper.validation_errors();
    }
    if (helper.translator != nullptr) {
        const char* translator = helper.translator();
        if (translator != nullptr && translator[0] != '\0') {
            result.translator = translator;
        }
    }
    if (helper.denorm != nullptr) {
        result.denorm_fallback = helper.denorm() != 0;
    }
    const bool translator_ok = ExternalLiveEvidenceMatches(
        external_backend, helper.translator != nullptr,
        helper.translator != nullptr ? result.translator.c_str() : nullptr);
    const bool validation_export_ok =
        !validation || helper.validation_errors != nullptr;
    result.external_verified = translator_ok && validation_export_ok;
    result.validation_clean =
        validation_export_ok &&
        (!validation ||
         (result.validation_enabled && result.validation_error_count == 0));
    if (!result.external_verified && result.error.empty()) {
        result.error =
            "external live renderer did not prove external shader use";
    }
    if (helper_status == 0) {
        result.outcome = "failed";
        result.error = message[0] != '\0' ? message : "helper GPU round trip failed";
        return result;
    }
    std::memcpy(result.helper_checksum.values, checksum, sizeof(checksum));
    result.cpu_checksum =
        vultra::translate::ComputeGpuChecksum(reference.data(), reference.size());
    result.checksum_match = result.helper_checksum == result.cpu_checksum;

    ComPtr<IDXGIKeyedMutex> mutex;
    hr = shared_texture.As(&mutex);
    if (!Check(hr, "IDXGIKeyedMutex query", &error)) {
        result.outcome = "failed";
        result.error = error;
        return result;
    }
    hr = mutex->AcquireSync(1, 5000);
    if (hr != S_OK && hr != WAIT_ABANDONED) {
        result.outcome = "failed";
        result.error = "AcquireSync failed (" + HrString(hr) + ")";
        return result;
    }
    result.keyed_mutex = true;
    D3D11_TEXTURE2D_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging_desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    hr = device->CreateTexture2D(&staging_desc, nullptr, staging.GetAddressOf());
    bool read_ok = Check(hr, "CreateTexture2D (staging)", &error);
    if (read_ok) {
        context->CopyResource(staging.Get(), shared_texture.Get());
        context->Flush();
        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        read_ok = Check(hr, "Map staging texture", &error);
        if (read_ok) {
            result.reference_match = CompareReference(
                mapped, reference, result.width, result.height,
                &result.mismatched_bytes, &result.max_delta);
            context->Unmap(staging.Get(), 0);
        }
    }
    result.keyed_mutex_release_ok = SUCCEEDED(mutex->ReleaseSync(0));
    if (!read_ok) {
        result.outcome = "failed";
        result.error = error;
        return result;
    }

    result.negative_cases.reserve(10);
    LiveSharedCase test_case;
    RunNegativeCase("null-capture", helper, nullptr, handle, result.width,
                    result.height, result.dxgi_format, luid,
                    "invalid live GPU-checksum arguments", &test_case);
    result.negative_cases.push_back(test_case);
    RunNegativeCase("missing-capture", helper, "Z:\\vultra-missing-capture", handle,
                    result.width, result.height, result.dxgi_format, luid,
                    "manifest.txt is missing", &test_case);
    result.negative_cases.push_back(test_case);
    RunNegativeCase("bad-format", helper, capture_dir.c_str(), handle, result.width,
                    result.height, 99, luid, "DXGI_FORMAT_R8G8B8A8_UNORM", &test_case);
    result.negative_cases.push_back(test_case);
    RunNegativeCase("bad-extent", helper, capture_dir.c_str(), handle, result.width + 1,
                    result.height, result.dxgi_format, luid,
                    "extent does not match", &test_case);
    result.negative_cases.push_back(test_case);
    RunNegativeCase("null-handle", helper, capture_dir.c_str(), nullptr, result.width,
                    result.height, result.dxgi_format, luid,
                    "invalid live GPU-checksum arguments", &test_case);
    result.negative_cases.push_back(test_case);
    if (luid != 0) {
        RunNegativeCase("wrong-luid", helper, capture_dir.c_str(), handle, result.width,
                        result.height, result.dxgi_format,
                        luid ^ 0xFFFFFFFFFFFFFFFFull,
                        "no usable Vulkan GPU matches", &test_case);
        result.negative_cases.push_back(test_case);
    }
    if (flag_test) {
        RunFlaggedNegativeCase("flag-null-handle", helper, capture_dir.c_str(), handle,
                               nullptr, result.width, result.height, result.dxgi_format,
                               luid, result.cpu_checksum.values,
                               "invalid live flagged-render arguments", &test_case);
        result.negative_cases.push_back(test_case);
        RunFlaggedNegativeCase("flag-bad-format", helper, capture_dir.c_str(), handle,
                               flag_guard.handle, result.width, result.height, 99, luid,
                               result.cpu_checksum.values,
                               "DXGI_FORMAT_R8G8B8A8_UNORM", &test_case);
        result.negative_cases.push_back(test_case);
        RunFlaggedNegativeCase("flag-bad-extent", helper, capture_dir.c_str(), handle,
                               flag_guard.handle, result.width + 1, result.height,
                               result.dxgi_format, luid, result.cpu_checksum.values,
                               "extent does not match", &test_case);
        result.negative_cases.push_back(test_case);
        if (luid != 0) {
            RunFlaggedNegativeCase(
                "flag-wrong-luid", helper, capture_dir.c_str(), handle,
                flag_guard.handle, result.width, result.height, result.dxgi_format,
                luid ^ 0xFFFFFFFFFFFFFFFFull, result.cpu_checksum.values,
                "no usable Vulkan GPU matches", &test_case);
            result.negative_cases.push_back(test_case);
        }
    }

    // Force an unsupported vertex format after Vulkan resources have been
    // created, exercising a post-allocation cleanup path.
    bool vertex_format_case_ran = false;
    bool vertex_format_cleanup_ok = true;
    const auto vertex_format_dir =
        std::filesystem::temp_directory_path() /
        ("vultra-live-vertex-format-" + std::to_string(GetCurrentProcessId()) +
         "-" + std::to_string(GetTickCount64()));
    std::string vertex_format_error;
    if (CreateUnsupportedVertexFormatCapture(capture, vertex_format_dir,
                                             &vertex_format_error)) {
        const std::string vertex_format_text =
            platform::Utf8FromWide(vertex_format_dir.wstring());
        RunNegativeCase("unsupported-vertex-format-cleanup", helper,
                        vertex_format_text.c_str(), handle, result.width,
                        result.height, result.dxgi_format, luid,
                        "captured vertex format is not supported", &test_case);
        result.negative_cases.push_back(test_case);
        vertex_format_case_ran = true;
        std::error_code cleanup_ec;
        std::filesystem::remove_all(vertex_format_dir, cleanup_ec);
        if (cleanup_ec) {
            vertex_format_cleanup_ok = false;
            result.error = "could not remove the vertex-format capture";
        }
    } else {
        result.error = vertex_format_error;
    }

    // Fault injection: hold key 0 so the helper's Vulkan keyed-mutex acquire
    // times out and the render must fail rather than upload.
    ComPtr<IDXGIKeyedMutex> inject_mutex;
    bool timeout_case_ran = false;
    if (SUCCEEDED(shared_texture.As(&inject_mutex)) && inject_mutex != nullptr &&
        inject_mutex->AcquireSync(0, 0) == S_OK) {
        std::atomic<bool> released{false};
        std::thread releaser([&] {
            Sleep(6000);
            if (!released.exchange(true)) inject_mutex->ReleaseSync(0);
        });
        RunNegativeCase("keyed-mutex-timeout", helper, capture_dir.c_str(), handle,
                        result.width, result.height, result.dxgi_format, luid,
                        "Vulkan submit failed", &test_case);
        result.negative_cases.push_back(test_case);
        if (!released.exchange(true)) inject_mutex->ReleaseSync(0);
        releaser.join();
        timeout_case_ran = true;
    }

    // A valid LUID for a different adapter: the D3D11 NT handle is same-device,
    // so import/render must fail rather than silently use the wrong GPU.
    uint64_t other_luid = 0;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> other;
        if (factory->EnumAdapters1(i, &other) == DXGI_ERROR_NOT_FOUND) break;
        if (other == nullptr) continue;
        DXGI_ADAPTER_DESC1 other_desc{};
        if (FAILED(other->GetDesc1(&other_desc))) continue;
        uint64_t candidate = 0;
        std::memcpy(&candidate, &other_desc.AdapterLuid, sizeof(candidate));
        if (candidate != 0 && candidate != luid) {
            other_luid = candidate;
            break;
        }
    }
    if (other_luid != 0) {
        RunNegativeCase("cross-adapter-luid", helper, capture_dir.c_str(), handle,
                        // The import must be rejected, but where it fails is
                        // driver-dependent: AMD rejects at the handle
                        // properties query, NVIDIA at memory allocation.
                        result.width, result.height, result.dxgi_format, other_luid,
                        "", &test_case);
        result.negative_cases.push_back(test_case);
    }

    const bool negatives_ok = std::all_of(
        result.negative_cases.begin(), result.negative_cases.end(),
        [](const LiveSharedCase& item) { return item.passed; });
    const size_t expected_cases =
        5 + (luid != 0 ? 1 : 0) + 1 + 1 + (other_luid != 0 ? 1 : 0) +
        (flag_test ? 3 + (luid != 0 ? 1 : 0) : 0);
    const bool case_count_ok = result.negative_cases.size() == expected_cases;
    result.success = result.checksum_match && result.reference_match &&
                     result.keyed_mutex_release_ok && timeout_case_ran &&
                     vertex_format_case_ran && vertex_format_cleanup_ok &&
                     negatives_ok && case_count_ok && result.validation_clean &&
                     result.external_verified &&
                     (!flag_test ||
                      (result.flag_match && result.flag_mismatch_detected) &&
        (!result.live_before_ran || result.live_before_match) &&
        (!result.chain_ran || result.chain_match) &&
        (!result.chain2_ran || result.chain2_match) &&
        (!result.chain3_ran || result.chain3_match) &&
        (!result.chain4_ran || result.chain4_match) &&
        (!result.chain5_ran || result.chain5_match) &&
        (!result.cross_chain2_ran || result.cross_chain2_match) &&
        (!result.cross_chain3_ran || result.cross_chain3_match) &&
        (!result.cross_chain4_ran || result.cross_chain4_match) &&
        (!result.cross_chain5_ran || result.cross_chain5_match));
    result.outcome = result.success ? "validated" : "failed";
    if (!result.success && result.error.empty()) {
        if (!result.checksum_match) {
            result.error = "helper GPU checksum does not match the CPU reduction";
        } else if (!result.reference_match) {
            result.error = "shared texture readback does not match rtv_after.bin";
        } else if (!result.keyed_mutex_release_ok) {
            result.error = "keyed-mutex release failed";
        } else if (!timeout_case_ran) {
            result.error = "keyed-mutex timeout injection did not run";
        } else if (!vertex_format_case_ran) {
            result.error = "unsupported-vertex-format cleanup case did not run";
        } else if (!negatives_ok) {
            result.error = "one or more negative helper cases were not rejected";
        } else if (!result.validation_clean) {
            result.error = "Vulkan validation was not clean or validation exports were missing";
        } else if (!result.external_verified) {
            result.error = "external live renderer did not prove external shader use";
        } else if (flag_test && !result.flag_match) {
            result.error = "GPU flag did not report a match for the expected checksum";
        } else if (flag_test && !result.flag_mismatch_detected) {
            result.error = "GPU flag did not report a mismatch for the wrong checksum";
        } else if (result.chain_ran && !result.chain_match) {
            result.error =
                "chained live-before replay did not match the next draw's reference";
        } else {
            result.error = "negative-case count was unexpected";
        }
    }
    return result;
}

json::Value LiveSharedHarnessToJson(const LiveSharedHarnessResult& result,
                                    const std::string& build,
                                    const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_live_shared_harness");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("gpu_index", result.gpu_index);
    root.Set("gpu_name", result.gpu_name);
    root.Set("vulkan_gpu", result.vulkan_gpu);
    root.Set("luid", result.luid);
    root.Set("capture_dir", result.capture_dir);
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("dxgi_format", result.dxgi_format);
    root.Set("helper_abi", result.helper_abi);
    const auto checksum_string = [](const vultra::translate::GpuChecksum& checksum) {
        char text[40] = {};
        std::snprintf(text, sizeof(text), "%08x%08x%08x%08x", checksum.values[0],
                      checksum.values[1], checksum.values[2], checksum.values[3]);
        return std::string(text);
    };
    root.Set("helper_checksum", checksum_string(result.helper_checksum));
    root.Set("cpu_checksum", checksum_string(result.cpu_checksum));
    root.Set("checksum_match", result.checksum_match);
    root.Set("reference_match", result.reference_match);
    root.Set("keyed_mutex", result.keyed_mutex);
    root.Set("keyed_mutex_release_ok", result.keyed_mutex_release_ok);
    root.Set("validation_requested", result.validation_requested);
    root.Set("validation_enabled", result.validation_enabled);
    root.Set("validation_error_count", result.validation_error_count);
    root.Set("validation_clean", result.validation_clean);
    root.Set("external_verified", result.external_verified);
    root.Set("translator", result.translator);
    root.Set("flag_test", result.flag_test);
    root.Set("flag_match", result.flag_match);
    root.Set("flag_mismatch_detected", result.flag_mismatch_detected);
    root.Set("live_before_ran", result.live_before_ran);
    root.Set("live_before_match", result.live_before_match);
    root.Set("live_before_flag_value", result.live_before_flag_value);
    root.Set("chain_ran", result.chain_ran);
    root.Set("chain_match", result.chain_match);
    root.Set("chain_flag_value", result.chain_flag_value);
    root.Set("chain2_ran", result.chain2_ran);
    root.Set("chain2_match", result.chain2_match);
    root.Set("chain2_flag_value", result.chain2_flag_value);
    root.Set("chain3_ran", result.chain3_ran);
    root.Set("chain3_match", result.chain3_match);
    root.Set("chain3_flag_value", result.chain3_flag_value);
    root.Set("chain4_ran", result.chain4_ran);
    root.Set("chain4_match", result.chain4_match);
    root.Set("chain4_flag_value", result.chain4_flag_value);
    root.Set("chain5_ran", result.chain5_ran);
    root.Set("chain5_match", result.chain5_match);
    root.Set("chain5_flag_value", result.chain5_flag_value);
    root.Set("chain_max_delta", result.chain_max_delta);
    root.Set("chain_mismatched_bytes", result.chain_mismatched_bytes);
    root.Set("chain_matching_rows", result.chain_matching_rows);
    root.Set("chain_acquired_key", result.chain_acquired_key);
    root.Set("cross_ran", result.cross_ran);
    root.Set("cross_match", result.cross_match);
    root.Set("cross_flag_value", result.cross_flag_value);
    root.Set("cross_chain2_ran", result.cross_chain2_ran);
    root.Set("cross_chain2_match", result.cross_chain2_match);
    root.Set("cross_chain2_flag_value", result.cross_chain2_flag_value);
    root.Set("cross_chain3_ran", result.cross_chain3_ran);
    root.Set("cross_chain3_match", result.cross_chain3_match);
    root.Set("cross_chain3_flag_value", result.cross_chain3_flag_value);
    root.Set("cross_chain4_ran", result.cross_chain4_ran);
    root.Set("cross_chain4_match", result.cross_chain4_match);
    root.Set("cross_chain4_flag_value", result.cross_chain4_flag_value);
    root.Set("cross_chain5_ran", result.cross_chain5_ran);
    root.Set("cross_chain5_match", result.cross_chain5_match);
    root.Set("cross_chain5_flag_value", result.cross_chain5_flag_value);
    root.Set("cross_error", result.cross_error);
    root.Set("cross_gpu_name", result.cross_gpu_name);
    root.Set("chain_host_mismatched_bytes", result.chain_host_mismatched_bytes);
    root.Set("chain_host_matching_rows", result.chain_host_matching_rows);
    root.Set("chain_source_mismatched_bytes", result.chain_source_mismatched_bytes);
    root.Set("chain_source_matching_rows", result.chain_source_matching_rows);
    root.Set("chain_input_mismatched_bytes", result.chain_input_mismatched_bytes);
    root.Set("chain_input_matching_rows", result.chain_input_matching_rows);
    root.Set("chain_flipped_rows", result.chain_flipped_rows);
    root.Set("chain_nonzero_rows", result.chain_nonzero_rows);
    root.Set("chain_error", result.chain_error);
    root.Set("flag_match_value", result.flag_match_value);
    root.Set("flag_mismatch_value", result.flag_mismatch_value);
    root.Set("denorm_flush_fallback", result.denorm_fallback);
    root.Set("helper_duration_ms", result.helper_duration_ms);
    root.Set("mismatched_bytes", static_cast<double>(result.mismatched_bytes));
    root.Set("max_delta", result.max_delta);
    json::Value cases = json::Value::Array{};
    for (const auto& item : result.negative_cases) {
        json::Value entry = json::Value::Object{};
        entry.Set("name", item.name);
        entry.Set("passed", item.passed);
        entry.Set("error", item.error);
        cases.Push(std::move(entry));
    }
    root.Set("negative_cases", std::move(cases));
    root.Set("note",
             "Out-of-game ABI-3/4+ round trip. The shared texture readback is "
             "compared byte-for-byte with rtv_after.bin and the helper GPU "
             "checksum is compared with the CPU reduction. This does not replace "
             "the in-game evidence and does not remove the 16-byte gate readback "
             "or captured-resource host uploads (T-107).");
    return root;
}

} // namespace vultra::bench
