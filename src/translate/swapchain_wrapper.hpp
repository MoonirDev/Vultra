#pragma once

#include "proxy_counters.hpp"
#include "overlay.hpp"

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_4.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace vultra::translate::detail {

inline void AppendCaptureLine(const wchar_t* path, const char* line) {
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
    CloseHandle(file);
}



// Thin COM wrapper around a real swapchain. The wrapper adopts the caller's
// creation reference; the caller receives the wrapper with a single reference.
// It implements IDXGISwapChain and IDXGISwapChain1 so Present and Present1 are
// counted. QueryInterface forwards newer interfaces (IDXGISwapChain2/3/4) to
// the real object.
using FrameResetFn = void (*)();

class VultraSwapChain final : public IDXGISwapChain1 {
public:
    VultraSwapChain(IDXGISwapChain* real, ProxyInterceptCounters* counters,
                    FrameResetFn frame_reset = nullptr)
        : real_(real), counters_(counters), frame_reset_(frame_reset) {
        if (real_ != nullptr) {
            real_->QueryInterface(IID_PPV_ARGS(&real1_));
            real_->QueryInterface(IID_PPV_ARGS(&real3_));
        }
        if (counters_ != nullptr) {
            counters_->swapchains_created.fetch_add(1, std::memory_order_relaxed);
        }
    }

    virtual ~VultraSwapChain() {
        if (real3_ != nullptr) real3_->Release();
        if (real1_ != nullptr) real1_->Release();
        if (real_ != nullptr) real_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv_object) override {
        if (ppv_object == nullptr) return E_POINTER;
        *ppv_object = nullptr;
        if (IsEqualIID(riid, __uuidof(IDXGISwapChain1))) {
            if (real1_ == nullptr) return E_NOINTERFACE;
            *ppv_object = static_cast<IDXGISwapChain1*>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IDXGIObject)) ||
            IsEqualIID(riid, __uuidof(IDXGIDeviceSubObject)) ||
            IsEqualIID(riid, __uuidof(IDXGISwapChain))) {
            *ppv_object = static_cast<IDXGISwapChain*>(this);
            AddRef();
            return S_OK;
        }
        return real_->QueryInterface(riid, ppv_object);
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refs_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (refs == 0) delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT data_size,
                                             const void* data) override {
        return real_->SetPrivateData(name, data_size, data);
    }

    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name,
                                                      const IUnknown* unknown) override {
        return real_->SetPrivateDataInterface(name, unknown);
    }

    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* data_size,
                                             void* data) override {
        return real_->GetPrivateData(name, data_size, data);
    }

    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override {
        return real_->GetParent(riid, parent);
    }

    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** device) override {
        return real_->GetDevice(riid, device);
    }

    HRESULT STDMETHODCALLTYPE Present(UINT sync_interval, UINT flags) override {
        {
            wchar_t path[MAX_PATH] = {};
            const DWORD length = GetEnvironmentVariableW(
                L"VULTRA_DXGI_LOG", path, MAX_PATH);
            if (length > 0 && length < MAX_PATH) {
                HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ,
                                          nullptr, OPEN_ALWAYS,
                                          FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file != INVALID_HANDLE_VALUE) {
                    const char line[] = "swapchain Present intercepted\n";
                    DWORD written = 0;
                    WriteFile(file, line, sizeof(line) - 1, &written, nullptr);
                    CloseHandle(file);
                }
            }
        }
        // Mirror the present through the Vulkan side of the D3D12 layer.
        {
            // The proxy is loaded as dxgi.dll; its directory holds the helper.
            HMODULE self = GetModuleHandleW(L"dxgi.dll");
            wchar_t path[MAX_PATH] = {};
            if (self != nullptr && GetModuleFileNameW(self, path, MAX_PATH) != 0) {
                std::wstring helper(path);
                const size_t slash = helper.find_last_of(L"\\");
                if (slash != std::wstring::npos) {
                    helper = helper.substr(0, slash + 1) +
                             L"vultra_d3d12_render.dll";
                    HMODULE module = LoadLibraryW(helper.c_str());
                    using PresentFn = int (*)(char*, size_t);
                    const auto present =
                        module != nullptr
                            ? reinterpret_cast<PresentFn>(
                                  GetProcAddress(module, "vultra_d3d12_present"))
                            : nullptr;
                    if (present != nullptr) {
                        char present_error[256] = {};
                        const int status = present(present_error,
                                                   sizeof(present_error));
                        wchar_t log_path[MAX_PATH] = {};
                        if (GetEnvironmentVariableW(L"VULTRA_DXGI_LOG", log_path,
                                                    MAX_PATH) > 0) {
                            HANDLE file = CreateFileW(
                                log_path, FILE_APPEND_DATA, FILE_SHARE_READ,
                                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                nullptr);
                            if (file != INVALID_HANDLE_VALUE) {
                                char line[320] = {};
                                std::snprintf(line, sizeof(line),
                                              "Vulkan present status=%d %s\n",
                                              status, present_error);
                                DWORD written = 0;
                                WriteFile(file, line,
                                          static_cast<DWORD>(std::strlen(line)),
                                          &written, nullptr);
                                CloseHandle(file);
                            }
                        }
                    }
                }
            }
        }
        if (frame_reset_ != nullptr) frame_reset_();
        SignalFrameReset();
        CaptureBackBuffer();
        overlay_.SetSwapChain(real_);
        overlay_.BeforePresent(real_);
        counters_->present_calls.fetch_add(1, std::memory_order_relaxed);
        counters_->last_sync_interval.store(sync_interval, std::memory_order_relaxed);
        counters_->last_flags.store(flags, std::memory_order_relaxed);
        const HRESULT hr = real_->Present(sync_interval, flags);
        counters_->last_present_hresult.store(hr, std::memory_order_relaxed);
        if (hr == S_OK) counters_->present_s_ok.fetch_add(1, std::memory_order_relaxed);
        if (hr == DXGI_STATUS_OCCLUDED) {
            counters_->present_occluded.fetch_add(1, std::memory_order_relaxed);
        }
        if (SUCCEEDED(hr)) {
            counters_->present_ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            counters_->present_failed.fetch_add(1, std::memory_order_relaxed);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE GetBuffer(UINT buffer, REFIID riid, void** surface) override {
        return real_->GetBuffer(buffer, riid, surface);
    }

    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL fullscreen,
                                                 IDXGIOutput* target) override {
        return real_->SetFullscreenState(fullscreen, target);
    }

    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* fullscreen,
                                                 IDXGIOutput** target) override {
        return real_->GetFullscreenState(fullscreen, target);
    }

    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* desc) override {
        return real_->GetDesc(desc);
    }

    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT buffer_count, UINT width, UINT height,
                                            DXGI_FORMAT new_format,
                                            UINT swap_chain_flags) override {
        counters_->resize_calls.fetch_add(1, std::memory_order_relaxed);
        overlay_.OnResize();
        const HRESULT hr =
            real_->ResizeBuffers(buffer_count, width, height, new_format, swap_chain_flags);
        counters_->last_resize_hresult.store(hr, std::memory_order_relaxed);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* new_target) override {
        return real_->ResizeTarget(new_target);
    }

    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** output) override {
        return real_->GetContainingOutput(output);
    }

    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* stats) override {
        return real_->GetFrameStatistics(stats);
    }

    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* last_present_count) override {
        return real_->GetLastPresentCount(last_present_count);
    }

    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1* desc) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetDesc1(desc);
    }

    HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* desc) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetFullscreenDesc(desc);
    }

    HRESULT STDMETHODCALLTYPE GetHwnd(HWND* hwnd) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetHwnd(hwnd);
    }

    HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID riid, void** window) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetCoreWindow(riid, window);
    }

    HRESULT STDMETHODCALLTYPE Present1(UINT sync_interval, UINT present_flags,
                                       const DXGI_PRESENT_PARAMETERS* parameters) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        if (frame_reset_ != nullptr) frame_reset_();
        SignalFrameReset();
        CaptureBackBuffer();
        overlay_.SetSwapChain(real_);
        overlay_.BeforePresent(real_);
        counters_->present1_calls.fetch_add(1, std::memory_order_relaxed);
        counters_->last_sync_interval.store(sync_interval, std::memory_order_relaxed);
        counters_->last_present1_flags.store(present_flags, std::memory_order_relaxed);
        counters_->last_present1_dirty_rects.store(
            parameters != nullptr ? parameters->DirtyRectsCount : 0, std::memory_order_relaxed);
        counters_->last_present1_scroll_rect.store(
            parameters != nullptr && parameters->pScrollRect != nullptr ? 1u : 0u,
            std::memory_order_relaxed);
        const HRESULT hr = real1_->Present1(sync_interval, present_flags, parameters);
        counters_->last_present1_hresult.store(hr, std::memory_order_relaxed);
        if (hr == S_OK) counters_->present1_s_ok.fetch_add(1, std::memory_order_relaxed);
        if (hr == DXGI_STATUS_OCCLUDED) {
            counters_->present1_occluded.fetch_add(1, std::memory_order_relaxed);
        }
        if (SUCCEEDED(hr)) {
            counters_->present1_ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            counters_->present1_failed.fetch_add(1, std::memory_order_relaxed);
        }
        return hr;
    }

    BOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override {
        if (real1_ == nullptr) return FALSE;
        return real1_->IsTemporaryMonoSupported();
    }

    HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput** output) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetRestrictToOutput(output);
    }

    HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA* color) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->SetBackgroundColor(color);
    }

    HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA* color) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetBackgroundColor(color);
    }

    HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION rotation) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->SetRotation(rotation);
    }

    HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION* rotation) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetRotation(rotation);
    }

private:
    void CaptureBackBuffer() {
        wchar_t path[MAX_PATH] = {};
        const DWORD length = GetEnvironmentVariableW(L"VULTRA_PROXY_CAPTURE", path, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) return;
        if (counters_ == nullptr) return;

        const uint64_t frame = counters_->captured_frames.load(std::memory_order_relaxed);
        UINT index = 0;
        if (real3_ != nullptr) index = real3_->GetCurrentBackBufferIndex();

        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* context = nullptr;
        ID3D11Texture2D* backbuffer = nullptr;
        ID3D11Texture2D* resolve = nullptr;
        ID3D11Texture2D* staging = nullptr;
        D3D11_TEXTURE2D_DESC desc{};
        D3D11_MAPPED_SUBRESOURCE mapped{};
        bool mapped_ok = false;
        const char* stage = "get-device";
        HRESULT hr = real_->GetDevice(IID_PPV_ARGS(&device));
        if (SUCCEEDED(hr)) {
            device->GetImmediateContext(&context);
            if (context == nullptr) hr = E_POINTER;
        }
        if (SUCCEEDED(hr)) {
            stage = "get-buffer";
            hr = real_->GetBuffer(index, IID_PPV_ARGS(&backbuffer));
        }
        if (SUCCEEDED(hr) && backbuffer != nullptr) {
            backbuffer->GetDesc(&desc);
            // A multisampled backbuffer cannot be copied directly into a
            // staging texture. Resolve it first, then copy the single-sample
            // result. Aperture's Source 2 swapchain is 4x MSAA sRGB.
            if (desc.SampleDesc.Count > 1) {
                D3D11_TEXTURE2D_DESC resolve_desc = desc;
                resolve_desc.SampleDesc.Count = 1;
                resolve_desc.SampleDesc.Quality = 0;
                resolve_desc.MipLevels = 1;
                resolve_desc.ArraySize = 1;
                resolve_desc.Usage = D3D11_USAGE_DEFAULT;
                resolve_desc.BindFlags = 0;
                resolve_desc.CPUAccessFlags = 0;
                resolve_desc.MiscFlags = 0;
                stage = "create-resolve";
                hr = device->CreateTexture2D(&resolve_desc, nullptr, &resolve);
                if (SUCCEEDED(hr) && resolve != nullptr) {
                    stage = "resolve";
                    context->ResolveSubresource(resolve, 0, backbuffer, 0, desc.Format);
                }
            }
            if (SUCCEEDED(hr)) {
                D3D11_TEXTURE2D_DESC staging_desc = desc;
                staging_desc.SampleDesc.Count = 1;
                staging_desc.SampleDesc.Quality = 0;
                staging_desc.MipLevels = 1;
                staging_desc.ArraySize = 1;
                staging_desc.Usage = D3D11_USAGE_STAGING;
                staging_desc.BindFlags = 0;
                staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                staging_desc.MiscFlags = 0;
                stage = "create-staging";
                hr = device->CreateTexture2D(&staging_desc, nullptr, &staging);
            }
        }
        if (SUCCEEDED(hr) && staging != nullptr && context != nullptr) {
            stage = "copy";
            context->CopyResource(staging, resolve != nullptr ? resolve : backbuffer);
            context->Flush();
            stage = "map";
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
            mapped_ok = SUCCEEDED(hr);
        }

        char line[256] = {};
        if (mapped_ok && mapped.pData != nullptr &&
            static_cast<size_t>(mapped.RowPitch) >= static_cast<size_t>(desc.Width) * 4) {
            uint64_t hash = 14695981039346656037ull;
            for (UINT y = 0; y < desc.Height; ++y) {
                const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                                  static_cast<size_t>(y) * mapped.RowPitch;
                for (UINT x = 0; x < desc.Width * 4; ++x) {
                    hash ^= row[x];
                    hash *= 1099511628211ull;
                }
            }
            wchar_t raw_path[MAX_PATH] = {};
            const DWORD raw_length =
                GetEnvironmentVariableW(L"VULTRA_PROXY_CAPTURE_RAW", raw_path, MAX_PATH);
            uint32_t raw_expected = 0;
            if (raw_length > 0 && raw_length < MAX_PATH &&
                (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                 desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM) &&
                counters_->raw_capture_written.compare_exchange_strong(
                    raw_expected, 1, std::memory_order_relaxed)) {
                std::vector<uint8_t> pixels(static_cast<size_t>(desc.Width) * desc.Height * 4);
                for (UINT y = 0; y < desc.Height; ++y) {
                    const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                                      static_cast<size_t>(y) * mapped.RowPitch;
                    std::memcpy(pixels.data() + static_cast<size_t>(y) * desc.Width * 4, row,
                                static_cast<size_t>(desc.Width) * 4);
                }
                bool written_ok = false;
                HANDLE raw_file = CreateFileW(raw_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                              FILE_ATTRIBUTE_NORMAL, nullptr);
                if (raw_file != INVALID_HANDLE_VALUE) {
                    DWORD raw_written = 0;
                    written_ok =
                        ::WriteFile(raw_file, pixels.data(),
                                    static_cast<DWORD>(pixels.size()), &raw_written, nullptr) !=
                            FALSE &&
                        raw_written == static_cast<DWORD>(pixels.size());
                    CloseHandle(raw_file);
                }
                if (!written_ok) {
                    counters_->raw_capture_written.store(0, std::memory_order_relaxed);
                } else {
                    const char* format_name =
                        desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM
                            ? "B8G8R8A8_UNORM"
                            : "R8G8B8A8_UNORM";
                    char metadata[512] = {};
                    std::snprintf(
                        metadata, sizeof(metadata),
                        "{\n  \"schema\": 1,\n  \"source\": "
                        "\"first-present-call-backbuffer\",\n  \"format\": %u,\n"
                        "  \"format_name\": \"%s\",\n  \"width\": %u,\n"
                        "  \"height\": %u,\n  \"bytes\": %llu,\n"
                        "  \"row_pitch\": %u\n}\n",
                        static_cast<unsigned>(desc.Format), format_name,
                        desc.Width, desc.Height,
                        static_cast<unsigned long long>(pixels.size()),
                        mapped.RowPitch);
                    std::wstring sidecar(raw_path);
                    sidecar += L".json";
                    HANDLE metadata_file = CreateFileW(
                        sidecar.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
                    bool metadata_ok = false;
                    if (metadata_file != INVALID_HANDLE_VALUE) {
                        DWORD metadata_written = 0;
                        metadata_ok =
                            ::WriteFile(metadata_file, metadata,
                                        static_cast<DWORD>(std::strlen(metadata)),
                                        &metadata_written, nullptr) != FALSE &&
                            metadata_written == std::strlen(metadata);
                        CloseHandle(metadata_file);
                    }
                    if (!metadata_ok) {
                        // Do not leave a raw frame without its format sidecar.
                        DeleteFileW(sidecar.c_str());
                        DeleteFileW(raw_path);
                        counters_->raw_capture_written.store(
                            0, std::memory_order_relaxed);
                    }
                }
            }
            wchar_t capture_dir[MAX_PATH] = {};
            const DWORD capture_dir_length = GetEnvironmentVariableW(
                L"VULTRA_PROXY_CAPTURE_DIR", capture_dir, MAX_PATH);
            wchar_t frame_limit_text[16] = {};
            uint32_t frame_limit = 8;
            if (GetEnvironmentVariableW(L"VULTRA_PROXY_CAPTURE_FRAMES",
                                        frame_limit_text, 16) > 0) {
                const unsigned long parsed = wcstoul(frame_limit_text, nullptr, 10);
                if (parsed > 0 && parsed <= 256) {
                    frame_limit = static_cast<uint32_t>(parsed);
                }
            }
            if (capture_dir_length > 0 && capture_dir_length < MAX_PATH &&
                (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                 desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM)) {
                static std::atomic<uint32_t> sequence_index{0};
                static std::wstring sequence_dir;
                static std::mutex sequence_mutex;
                std::lock_guard<std::mutex> lock(sequence_mutex);
                if (sequence_dir != capture_dir) {
                    sequence_dir = capture_dir;
                    sequence_index.store(0, std::memory_order_relaxed);
                }
                const uint32_t sequence_slot = sequence_index.fetch_add(1);
                if (sequence_slot < frame_limit) {
                    CreateDirectoryW(capture_dir, nullptr);
                    std::vector<uint8_t> pixels(static_cast<size_t>(desc.Width) *
                                                desc.Height * 4);
                    for (UINT y = 0; y < desc.Height; ++y) {
                        const auto* row = static_cast<const uint8_t*>(mapped.pData) +
                                          static_cast<size_t>(y) * mapped.RowPitch;
                        std::memcpy(pixels.data() + static_cast<size_t>(y) * desc.Width * 4,
                                    row, static_cast<size_t>(desc.Width) * 4);
                    }
                    wchar_t file_name[64] = {};
                    swprintf(file_name, 64, L"frame_%04u.bin", sequence_slot);
                    const std::wstring file_path =
                        std::wstring(capture_dir) + L"\\" + file_name;
                    const std::wstring manifest_path =
                        std::wstring(capture_dir) + L"\\manifest.txt";
                    if (sequence_slot == 0) {
                        DeleteFileW(manifest_path.c_str());
                    }
                    bool written = false;
                    HANDLE file = CreateFileW(file_path.c_str(), GENERIC_WRITE, 0, nullptr,
                                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (file != INVALID_HANDLE_VALUE) {
                        DWORD written_bytes = 0;
                        written =
                            ::WriteFile(file, pixels.data(),
                                        static_cast<DWORD>(pixels.size()),
                                        &written_bytes, nullptr) != FALSE &&
                            written_bytes == static_cast<DWORD>(pixels.size());
                        CloseHandle(file);
                    }
                    if (written) {
                        char manifest_line[320] = {};
                        std::snprintf(
                            manifest_line, sizeof(manifest_line),
                            "frame=%u width=%u height=%u format=%u checksum=0x%016llx "
                            "file=frame_%04u.bin\n",
                            sequence_slot, desc.Width, desc.Height,
                            static_cast<unsigned>(desc.Format),
                            static_cast<unsigned long long>(hash), sequence_slot);
                        AppendCaptureLine(manifest_path.c_str(), manifest_line);
                    }
                }
            }
            counters_->captured_frames.fetch_add(1, std::memory_order_relaxed);
            std::snprintf(line, sizeof(line),
                          "frame=%llu width=%u height=%u format=%u checksum=0x%016llx\n",
                          static_cast<unsigned long long>(frame), desc.Width, desc.Height,
                          static_cast<unsigned>(desc.Format),
                          static_cast<unsigned long long>(hash));
        } else {
            counters_->capture_failures.fetch_add(1, std::memory_order_relaxed);
            std::snprintf(line, sizeof(line),
                          "capture_error=0x%08X frame=%llu stage=%s format=%u width=%u "
                          "height=%u samples=%u index=%u\n",
                          static_cast<unsigned>(hr),
                          static_cast<unsigned long long>(frame), stage,
                          static_cast<unsigned>(desc.Format), desc.Width, desc.Height,
                          desc.SampleDesc.Count, index);
        }
        AppendCaptureLine(path, line);

        if (mapped_ok) context->Unmap(staging, 0);
        if (staging) staging->Release();
        if (resolve) resolve->Release();
        if (backbuffer) backbuffer->Release();
        if (context) context->Release();
        if (device) device->Release();
    }

    IDXGISwapChain* real_ = nullptr;
    IDXGISwapChain1* real1_ = nullptr;
    IDXGISwapChain3* real3_ = nullptr;
    ProxyInterceptCounters* counters_ = nullptr;
    FrameResetFn frame_reset_ = nullptr;
    VultraOverlay overlay_;
    std::atomic<ULONG> refs_{1};
};

inline HRESULT WrapSwapChain(IDXGISwapChain** swap_chain, ProxyInterceptCounters* counters,
                             FrameResetFn frame_reset = nullptr) {
    if (swap_chain == nullptr || *swap_chain == nullptr) return S_OK;
    auto* wrapper = new (std::nothrow) VultraSwapChain(*swap_chain, counters, frame_reset);
    if (wrapper == nullptr) return E_OUTOFMEMORY;
    // The wrapper adopts the creation reference held by *swap_chain.
    *swap_chain = wrapper;
    return S_OK;
}

} // namespace vultra::translate::detail
