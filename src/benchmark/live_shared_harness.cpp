#include "vultra/benchmark/live_shared_harness.hpp"

#include "vultra/core/platform.hpp"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace vultra::bench {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint32_t kExpectedFormat = 28; // DXGI_FORMAT_R8G8B8A8_UNORM view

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
    VersionFn version = nullptr;
    SharedGpuFn shared_gpu = nullptr;

    ~LiveHelper() {
        if (module != nullptr) FreeLibrary(module);
    }

    bool Load(std::string* error) {
        wchar_t path[MAX_PATH] = {};
        DWORD length = GetEnvironmentVariableW(L"VULTRA_LIVE_RENDERER", path, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) {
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
        module = LoadLibraryW(path);
        if (module == nullptr) {
            if (error) *error = "could not load vultra_live_render.dll";
            return false;
        }
        version = reinterpret_cast<VersionFn>(
            GetProcAddress(module, "VultraLiveRenderAbiVersion"));
        shared_gpu = reinterpret_cast<SharedGpuFn>(
            GetProcAddress(module, "VultraLiveRenderSharedGpu"));
        if (version == nullptr || shared_gpu == nullptr) {
            if (error) *error = "helper is missing ABI-3 shared-GPU exports";
            return false;
        }
        if (version() < 3) {
            if (error) *error = "helper ABI is older than 3";
            return false;
        }
        return true;
    }
};

bool CompareReference(const D3D11_MAPPED_SUBRESOURCE& mapped,
                      const std::vector<uint8_t>& reference, uint32_t width,
                      uint32_t height, uint64_t* mismatched_bytes,
                      uint32_t* max_delta) {
    uint64_t mismatches = 0;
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
                     uint64_t luid, LiveSharedCase* result) {
    unsigned checksum[4] = {};
    char error[256] = {};
    const int status = helper.shared_gpu(capture, handle, width, height, format,
                                         luid, 1, 1, checksum, error, sizeof(error));
    result->name = name;
    result->passed = status == 0;
    result->error = error;
    return result->passed;
}

} // namespace

LiveSharedHarnessResult RunLiveSharedHarness(const std::string& capture_dir,
                                             uint32_t gpu_index) {
    LiveSharedHarnessResult result;
    result.capture_dir = capture_dir;
    result.gpu_index = gpu_index;
    std::string error;
    const std::filesystem::path capture = platform::WideFromUtf8(capture_dir);
    if (!ParseManifest(capture / "manifest.txt", &result.width, &result.height,
                       &result.dxgi_format, &error)) {
        result.outcome = "setup-failed";
        result.error = error;
        return result;
    }
    if (result.dxgi_format != kExpectedFormat) {
        result.outcome = "unsupported";
        result.error = "harness currently supports R8G8B8A8_UNORM captures";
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

    unsigned checksum[4] = {};
    char message[512] = {};
    const int helper_status = helper.shared_gpu(
        capture_dir.c_str(), handle, result.width, result.height, result.dxgi_format,
        luid, 1, 1, checksum, message, sizeof(message));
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
    if (hr != S_OK) {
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
    mutex->ReleaseSync(0);
    if (!read_ok) {
        result.outcome = "failed";
        result.error = error;
        return result;
    }

    result.negative_cases.reserve(6);
    LiveSharedCase test_case;
    RunNegativeCase("null-capture", helper, nullptr, handle, result.width,
                    result.height, result.dxgi_format, luid, &test_case);
    result.negative_cases.push_back(test_case);
    RunNegativeCase("missing-capture", helper, "Z:\\vultra-missing-capture", handle,
                    result.width, result.height, result.dxgi_format, luid, &test_case);
    result.negative_cases.push_back(test_case);
    RunNegativeCase("bad-format", helper, capture_dir.c_str(), handle, result.width,
                    result.height, 99, luid, &test_case);
    result.negative_cases.push_back(test_case);
    RunNegativeCase("bad-extent", helper, capture_dir.c_str(), handle, result.width + 1,
                    result.height, result.dxgi_format, luid, &test_case);
    result.negative_cases.push_back(test_case);
    RunNegativeCase("null-handle", helper, capture_dir.c_str(), nullptr, result.width,
                    result.height, result.dxgi_format, luid, &test_case);
    result.negative_cases.push_back(test_case);
    if (luid != 0) {
        RunNegativeCase("wrong-luid", helper, capture_dir.c_str(), handle, result.width,
                        result.height, result.dxgi_format, luid ^ 0xFFFFFFFFFFFFFFFFull,
                        &test_case);
        result.negative_cases.push_back(test_case);
    }

    const bool negatives_ok = std::all_of(
        result.negative_cases.begin(), result.negative_cases.end(),
        [](const LiveSharedCase& item) { return item.passed; });
    result.success = result.checksum_match && result.reference_match && negatives_ok;
    result.outcome = result.success ? "validated" : "failed";
    if (!result.success && result.error.empty()) {
        if (!result.checksum_match) {
            result.error = "helper GPU checksum does not match the CPU reduction";
        } else if (!result.reference_match) {
            result.error = "shared texture readback does not match rtv_after.bin";
        } else {
            result.error = "one or more negative helper cases were not rejected";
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
             "Out-of-game ABI-3 round trip. The shared texture readback is "
             "compared byte-for-byte with rtv_after.bin and the helper GPU "
             "checksum is compared with the CPU reduction. This does not replace "
             "the in-game evidence and does not remove the 16-byte gate readback "
             "or captured-resource host uploads (T-107).");
    return root;
}

} // namespace vultra::bench
