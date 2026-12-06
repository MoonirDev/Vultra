#include "vultra/translate/dxgi_probe.hpp"

#include "d3d_common.hpp"

#include <windows.h>

#include <dxgi.h>

#include <cstdio>
#include <string>
#include <utility>

namespace vultra::translate {
namespace {

using detail::HexHResult;
using detail::Narrow;

std::string LuidString(const LUID& luid) {
    char buffer[32] = {};
    const unsigned long long value =
        (static_cast<unsigned long long>(static_cast<unsigned>(luid.HighPart)) << 32) |
        static_cast<unsigned long long>(luid.LowPart);
    std::snprintf(buffer, sizeof(buffer), "%016llX", value);
    return buffer;
}

} // namespace

DxgiProbeResult RunDxgiProbe() {
    DxgiProbeResult result;
    result.outcome = "dxgi-adapter-probe";

    IDXGIFactory1* factory = nullptr;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || factory == nullptr) {
        result.outcome = "failed";
        result.error = "CreateDXGIFactory1 failed (" + HexHResult(static_cast<int32_t>(hr)) + ")";
        return result;
    }

    for (UINT index = 0;; ++index) {
        IDXGIAdapter1* adapter = nullptr;
        hr = factory->EnumAdapters1(index, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr) || adapter == nullptr) {
            result.outcome = "failed";
            result.error = "EnumAdapters1 failed at index " + std::to_string(index) + " (" +
                           HexHResult(static_cast<int32_t>(hr)) + ")";
            break;
        }

        DXGI_ADAPTER_DESC1 desc{};
        const HRESULT desc_result = adapter->GetDesc1(&desc);
        if (FAILED(desc_result)) {
            adapter->Release();
            result.outcome = "failed";
            result.error = "GetDesc1 failed at index " + std::to_string(index) + " (" +
                           HexHResult(static_cast<int32_t>(desc_result)) + ")";
            break;
        }

        DxgiAdapterInfo info;
        info.index = index;
        info.description = Narrow(std::wstring(desc.Description));
        info.vendor_id = desc.VendorId;
        info.device_id = desc.DeviceId;
        info.subsystem_id = desc.SubSysId;
        info.revision = desc.Revision;
        info.dedicated_video_memory = static_cast<uint64_t>(desc.DedicatedVideoMemory);
        info.dedicated_system_memory = static_cast<uint64_t>(desc.DedicatedSystemMemory);
        info.shared_system_memory = static_cast<uint64_t>(desc.SharedSystemMemory);
        info.luid = LuidString(desc.AdapterLuid);
        info.software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        info.remote = (desc.Flags & DXGI_ADAPTER_FLAG_REMOTE) != 0;
        result.adapters.push_back(std::move(info));
        adapter->Release();
    }

    factory->Release();
    if (result.outcome != "failed") {
        result.outcome = "dxgi-adapters-enumerated";
        result.success = true;
    }
    return result;
}

json::Value DxgiProbeToJson(const DxgiProbeResult& result, const std::string& build,
                            const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_dxgi_adapters");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("note",
             "Read-only DXGI adapter enumeration. No D3D device, swapchain, rendering "
             "context, hooking or injection is used.");

    json::Value adapters = json::Value::Array{};
    for (const auto& adapter : result.adapters) {
        json::Value entry = json::Value::Object{};
        entry.Set("index", adapter.index);
        entry.Set("description", adapter.description);
        entry.Set("vendor_id", adapter.vendor_id);
        entry.Set("device_id", adapter.device_id);
        entry.Set("subsystem_id", adapter.subsystem_id);
        entry.Set("revision", adapter.revision);
        entry.Set("dedicated_video_memory", adapter.dedicated_video_memory);
        entry.Set("dedicated_system_memory", adapter.dedicated_system_memory);
        entry.Set("shared_system_memory", adapter.shared_system_memory);
        entry.Set("luid", adapter.luid);
        entry.Set("software", adapter.software);
        entry.Set("remote", adapter.remote);
        adapters.Push(std::move(entry));
    }
    root.Set("adapter_count", static_cast<uint32_t>(result.adapters.size()));
    root.Set("adapters", std::move(adapters));
    return root;
}

} // namespace vultra::translate
