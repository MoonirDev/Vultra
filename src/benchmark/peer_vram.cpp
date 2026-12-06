#include "vultra/benchmark/peer_vram.hpp"

#include "benchmark/common.hpp"
#include "vultra/benchmark/report.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vultra::bench {
namespace {

using CUresult = int;
using CUdevice = int;
using CUcontext = void*;
using CUdeviceptr = unsigned long long;

struct CUuuid {
    char bytes[16];
};

constexpr CUresult kCudaSuccess = 0;
constexpr CUresult kCudaErrorPeerAccessAlreadyEnabled = 704;

struct CudaApi {
    HMODULE module = nullptr;
    CUresult(__stdcall* cuInit)(unsigned int) = nullptr;
    CUresult(__stdcall* cuDeviceGetCount)(int*) = nullptr;
    CUresult(__stdcall* cuDeviceGet)(CUdevice*, int) = nullptr;
    CUresult(__stdcall* cuDeviceGetName)(char*, int, CUdevice) = nullptr;
    CUresult(__stdcall* cuDeviceGetUuid)(CUuuid*, CUdevice) = nullptr;
    CUresult(__stdcall* cuDeviceCanAccessPeer)(int*, CUdevice, CUdevice) = nullptr;
    CUresult(__stdcall* cuCtxCreate)(CUcontext*, unsigned int, CUdevice) = nullptr;
    CUresult(__stdcall* cuCtxDestroy)(CUcontext) = nullptr;
    CUresult(__stdcall* cuCtxSetCurrent)(CUcontext) = nullptr;
    CUresult(__stdcall* cuCtxEnablePeerAccess)(CUcontext, unsigned int) = nullptr;
    CUresult(__stdcall* cuMemAlloc)(CUdeviceptr*, size_t) = nullptr;
    CUresult(__stdcall* cuMemFree)(CUdeviceptr) = nullptr;
    CUresult(__stdcall* cuMemcpyHtoD)(CUdeviceptr, const void*, size_t) = nullptr;
    CUresult(__stdcall* cuMemcpyDtoH)(void*, CUdeviceptr, size_t) = nullptr;
    CUresult(__stdcall* cuMemcpyPeer)(CUdeviceptr, CUcontext, CUdeviceptr, CUcontext, size_t) = nullptr;
    CUresult(__stdcall* cuCtxSynchronize)() = nullptr;
    CUresult(__stdcall* cuGetErrorName)(CUresult, const char**) = nullptr;

    ~CudaApi() {
        if (module) FreeLibrary(module);
    }

    bool Load(std::string* error) {
        module = LoadLibraryW(L"nvcuda.dll");
        if (!module) {
            if (error) *error = "nvcuda.dll is not available";
            return false;
        }
        const auto load = [&](const char* name) -> FARPROC { return GetProcAddress(module, name); };
        cuInit = reinterpret_cast<decltype(cuInit)>(load("cuInit"));
        cuDeviceGetCount = reinterpret_cast<decltype(cuDeviceGetCount)>(load("cuDeviceGetCount"));
        cuDeviceGet = reinterpret_cast<decltype(cuDeviceGet)>(load("cuDeviceGet"));
        cuDeviceGetName = reinterpret_cast<decltype(cuDeviceGetName)>(load("cuDeviceGetName"));
        cuDeviceGetUuid = reinterpret_cast<decltype(cuDeviceGetUuid)>(load("cuDeviceGetUuid"));
        cuDeviceCanAccessPeer =
            reinterpret_cast<decltype(cuDeviceCanAccessPeer)>(load("cuDeviceCanAccessPeer"));
        cuCtxCreate = reinterpret_cast<decltype(cuCtxCreate)>(load("cuCtxCreate_v2"));
        cuCtxDestroy = reinterpret_cast<decltype(cuCtxDestroy)>(load("cuCtxDestroy_v2"));
        cuCtxSetCurrent = reinterpret_cast<decltype(cuCtxSetCurrent)>(load("cuCtxSetCurrent"));
        cuCtxEnablePeerAccess =
            reinterpret_cast<decltype(cuCtxEnablePeerAccess)>(load("cuCtxEnablePeerAccess"));
        cuMemAlloc = reinterpret_cast<decltype(cuMemAlloc)>(load("cuMemAlloc_v2"));
        cuMemFree = reinterpret_cast<decltype(cuMemFree)>(load("cuMemFree_v2"));
        cuMemcpyHtoD = reinterpret_cast<decltype(cuMemcpyHtoD)>(load("cuMemcpyHtoD_v2"));
        cuMemcpyDtoH = reinterpret_cast<decltype(cuMemcpyDtoH)>(load("cuMemcpyDtoH_v2"));
        cuMemcpyPeer = reinterpret_cast<decltype(cuMemcpyPeer)>(load("cuMemcpyPeer"));
        cuCtxSynchronize = reinterpret_cast<decltype(cuCtxSynchronize)>(load("cuCtxSynchronize"));
        cuGetErrorName = reinterpret_cast<decltype(cuGetErrorName)>(load("cuGetErrorName"));

        if (!cuInit || !cuDeviceGetCount || !cuDeviceGet || !cuDeviceGetName ||
            !cuDeviceCanAccessPeer) {
            if (error) *error = "required CUDA driver entry points are missing";
            return false;
        }
        return true;
    }
};

std::string CudaError(const CudaApi& api, CUresult result) {
    const char* name = nullptr;
    if (api.cuGetErrorName && api.cuGetErrorName(result, &name) == kCudaSuccess && name) {
        return name;
    }
    return "CUresult " + std::to_string(result);
}

std::string CudaUuidString(const CUuuid& uuid) {
    char buffer[40];
    std::snprintf(buffer, sizeof(buffer),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  static_cast<unsigned char>(uuid.bytes[0]), static_cast<unsigned char>(uuid.bytes[1]),
                  static_cast<unsigned char>(uuid.bytes[2]), static_cast<unsigned char>(uuid.bytes[3]),
                  static_cast<unsigned char>(uuid.bytes[4]), static_cast<unsigned char>(uuid.bytes[5]),
                  static_cast<unsigned char>(uuid.bytes[6]), static_cast<unsigned char>(uuid.bytes[7]),
                  static_cast<unsigned char>(uuid.bytes[8]), static_cast<unsigned char>(uuid.bytes[9]),
                  static_cast<unsigned char>(uuid.bytes[10]), static_cast<unsigned char>(uuid.bytes[11]),
                  static_cast<unsigned char>(uuid.bytes[12]), static_cast<unsigned char>(uuid.bytes[13]),
                  static_cast<unsigned char>(uuid.bytes[14]), static_cast<unsigned char>(uuid.bytes[15]));
    return buffer;
}

bool SamePhysicalDevice(const gpu::GpuInfo& left, const gpu::GpuInfo& right) {
    if (left.physical_device == right.physical_device) return true;
    if (left.has_device_uuid && right.has_device_uuid && left.device_uuid == right.device_uuid) return true;
    if (left.has_device_luid && right.has_device_luid && left.device_luid == right.device_luid) return true;
    return false;
}

std::vector<uint8_t> MakePattern() {
    std::vector<uint8_t> pattern(4ull * 1024ull * 1024ull);
    for (size_t i = 0; i < pattern.size(); ++i) {
        pattern[i] = static_cast<uint8_t>((i * 31u + (i >> 8) * 17u + 7u) & 0xFFu);
    }
    return pattern;
}

bool MatchCudaDevice(const CudaApi& api, const gpu::GpuInfo& gpu, int device, CUuuid* uuid) {
    if (!api.cuDeviceGetUuid || !uuid) return false;
    if (api.cuDeviceGetUuid(uuid, device) != kCudaSuccess) return false;
    if (gpu.has_device_uuid) {
        return std::memcmp(uuid->bytes, gpu.device_uuid.data(), gpu.device_uuid.size()) == 0;
    }
    char name[256] = {};
    if (api.cuDeviceGetName(name, sizeof(name), device) != kCudaSuccess) return false;
    return gpu.name == name;
}

double MebibytesPerSecond(uint64_t bytes, double ms) {
    if (ms <= 0.0) return 0.0;
    return static_cast<double>(bytes) / (ms / 1000.0) / (1024.0 * 1024.0);
}

} // namespace

PeerVramResult RunPeerVramProbe(const std::vector<gpu::GpuInfo>& gpus,
                                const std::vector<uint32_t>& gpu_indices, uint32_t iterations) {
    PeerVramResult result;
    result.bytes = 4ull * 1024ull * 1024ull;
    result.iterations = iterations == 0 ? 1 : iterations;

    std::vector<gpu::GpuInfo> selected;
    if (gpu_indices.empty()) {
        for (const auto& gpu : gpus) {
            if (gpu.usable_for_benchmark()) selected.push_back(gpu);
        }
        SortGpusForBenchmark(selected);
        if (selected.size() > 2) selected.resize(2);
    } else {
        for (const uint32_t index : gpu_indices) {
            const auto it = std::find_if(gpus.begin(), gpus.end(),
                                         [&](const gpu::GpuInfo& gpu) { return gpu.index == index; });
            if (it == gpus.end() || !it->usable_for_benchmark()) {
                result.outcome = "unsupported";
                result.error = "requested GPU index " + std::to_string(index) + " is not usable";
                return result;
            }
            selected.push_back(*it);
        }
    }
    if (selected.size() != 2 || selected[0].index == selected[1].index ||
        SamePhysicalDevice(selected[0], selected[1])) {
        result.outcome = "unsupported";
        result.error = "peer-VRAM probe requires two distinct usable GPUs";
        return result;
    }

    result.source_index = selected[0].index;
    result.destination_index = selected[1].index;
    result.source_name = selected[0].name;
    result.destination_name = selected[1].name;
    result.source_uuid = selected[0].UuidString();
    result.destination_uuid = selected[1].UuidString();
    result.source_group = selected[0].GroupSummary();
    result.destination_group = selected[1].GroupSummary();
    result.same_vulkan_device_group =
        selected[0].device_group_index == selected[1].device_group_index;

    CudaApi api;
    std::string error;
    if (!api.Load(&error)) {
        result.outcome = "unsupported";
        result.error = error;
        return result;
    }
    result.cuda_available = true;

    const CUresult init = api.cuInit(0);
    if (init != kCudaSuccess) {
        result.outcome = "unsupported";
        result.error = "cuInit failed: " + CudaError(api, init);
        return result;
    }
    int count = 0;
    if (api.cuDeviceGetCount(&count) != kCudaSuccess || count <= 0) {
        result.outcome = "unsupported";
        result.error = "CUDA reports no devices";
        return result;
    }

    int source_device = -1;
    int destination_device = -1;
    CUuuid source_uuid{};
    CUuuid destination_uuid{};
    for (int device = 0; device < count; ++device) {
        CUdevice cuda_device = 0;
        if (api.cuDeviceGet(&cuda_device, device) != kCudaSuccess) continue;
        CUuuid uuid{};
        if (source_device < 0 && MatchCudaDevice(api, selected[0], cuda_device, &uuid)) {
            source_device = cuda_device;
            source_uuid = uuid;
        } else if (destination_device < 0 && MatchCudaDevice(api, selected[1], cuda_device, &uuid)) {
            destination_device = cuda_device;
            destination_uuid = uuid;
        }
    }
    if (source_device < 0 || destination_device < 0) {
        result.outcome = "unsupported";
        result.error = "no CUDA device matched both selected Vulkan GPUs";
        return result;
    }
    result.source_cuda_device = source_device;
    result.destination_cuda_device = destination_device;
    result.source_cuda_uuid = CudaUuidString(source_uuid);
    result.destination_cuda_uuid = CudaUuidString(destination_uuid);

    int source_can_access = 0;
    int destination_can_access = 0;
    const CUresult source_access =
        api.cuDeviceCanAccessPeer(&source_can_access, source_device, destination_device);
    const CUresult destination_access =
        api.cuDeviceCanAccessPeer(&destination_can_access, destination_device, source_device);
    if (source_access != kCudaSuccess || destination_access != kCudaSuccess) {
        result.outcome = "unsupported";
        result.error = "cuDeviceCanAccessPeer failed";
        return result;
    }
    result.source_can_access_peer = source_can_access != 0;
    result.destination_can_access_peer = destination_can_access != 0;
    if (!result.source_can_access_peer || !result.destination_can_access_peer) {
        result.outcome = "unsupported";
        result.error = "CUDA reports no peer access between " + selected[0].name + " and " +
                       selected[1].name;
        return result;
    }

    if (!api.cuCtxCreate || !api.cuCtxDestroy || !api.cuCtxSetCurrent || !api.cuCtxEnablePeerAccess ||
        !api.cuMemAlloc || !api.cuMemFree || !api.cuMemcpyHtoD || !api.cuMemcpyDtoH ||
        !api.cuMemcpyPeer || !api.cuCtxSynchronize) {
        result.outcome = "setup-failed";
        result.error = "CUDA peer-copy entry points are missing";
        return result;
    }

    result.attempted = true;
    CUcontext source_context = nullptr;
    CUcontext destination_context = nullptr;
    CUdeviceptr source_pointer = 0;
    CUdeviceptr destination_pointer = 0;
    const auto cleanup = [&]() {
        if (source_context) {
            api.cuCtxSetCurrent(source_context);
            if (source_pointer) api.cuMemFree(source_pointer);
        }
        if (destination_context) {
            api.cuCtxSetCurrent(destination_context);
            if (destination_pointer) api.cuMemFree(destination_pointer);
        }
        api.cuCtxSetCurrent(nullptr);
        if (source_context) api.cuCtxDestroy(source_context);
        if (destination_context) api.cuCtxDestroy(destination_context);
    };

    CUresult status = api.cuCtxCreate(&source_context, 0, source_device);
    if (status != kCudaSuccess) {
        result.outcome = "setup-failed";
        result.error = "cuCtxCreate (source) failed: " + CudaError(api, status);
        cleanup();
        return result;
    }
    status = api.cuCtxCreate(&destination_context, 0, destination_device);
    if (status != kCudaSuccess) {
        result.outcome = "setup-failed";
        result.error = "cuCtxCreate (destination) failed: " + CudaError(api, status);
        cleanup();
        return result;
    }

    api.cuCtxSetCurrent(source_context);
    status = api.cuMemAlloc(&source_pointer, result.bytes);
    if (status != kCudaSuccess) {
        result.outcome = "setup-failed";
        result.error = "cuMemAlloc (source) failed: " + CudaError(api, status);
        cleanup();
        return result;
    }
    api.cuCtxSetCurrent(destination_context);
    status = api.cuMemAlloc(&destination_pointer, result.bytes);
    if (status != kCudaSuccess) {
        result.outcome = "setup-failed";
        result.error = "cuMemAlloc (destination) failed: " + CudaError(api, status);
        cleanup();
        return result;
    }

    api.cuCtxSetCurrent(source_context);
    status = api.cuCtxEnablePeerAccess(destination_context, 0);
    if (status != kCudaSuccess && status != kCudaErrorPeerAccessAlreadyEnabled) {
        result.outcome = "setup-failed";
        result.error = "cuCtxEnablePeerAccess (source) failed: " + CudaError(api, status);
        cleanup();
        return result;
    }
    api.cuCtxSetCurrent(destination_context);
    status = api.cuCtxEnablePeerAccess(source_context, 0);
    if (status != kCudaSuccess && status != kCudaErrorPeerAccessAlreadyEnabled) {
        result.outcome = "setup-failed";
        result.error = "cuCtxEnablePeerAccess (destination) failed: " + CudaError(api, status);
        cleanup();
        return result;
    }

    const std::vector<uint8_t> pattern = MakePattern();
    api.cuCtxSetCurrent(source_context);
    status = api.cuMemcpyHtoD(source_pointer, pattern.data(), pattern.size());
    if (status != kCudaSuccess) {
        result.outcome = "setup-failed";
        result.error = "cuMemcpyHtoD failed: " + CudaError(api, status);
        cleanup();
        return result;
    }

    std::vector<uint8_t> readback(static_cast<size_t>(result.bytes));
    const auto copy_once = [&](double* elapsed_ms) -> bool {
        api.cuCtxSetCurrent(destination_context);
        const double start = NowMs();
        const CUresult copy = api.cuMemcpyPeer(destination_pointer, destination_context, source_pointer,
                                               source_context, result.bytes);
        if (copy != kCudaSuccess) {
            result.error = "cuMemcpyPeer failed: " + CudaError(api, copy);
            return false;
        }
        const CUresult sync = api.cuCtxSynchronize();
        if (sync != kCudaSuccess) {
            result.error = "cuCtxSynchronize failed: " + CudaError(api, sync);
            return false;
        }
        *elapsed_ms = NowMs() - start;
        return true;
    };

    double warmup_ms = 0.0;
    if (!copy_once(&warmup_ms)) {
        result.outcome = "failed";
        cleanup();
        return result;
    }
    result.warmup_iterations = 1;

    std::vector<double> times;
    times.reserve(result.iterations);
    for (uint32_t i = 0; i < result.iterations; ++i) {
        double elapsed = 0.0;
        if (!copy_once(&elapsed)) {
            result.outcome = "failed";
            cleanup();
            return result;
        }
        times.push_back(elapsed);
        result.completed_iterations = i + 1;
    }

    api.cuCtxSetCurrent(destination_context);
    status = api.cuMemcpyDtoH(readback.data(), destination_pointer, result.bytes);
    if (status != kCudaSuccess) {
        result.outcome = "failed";
        result.error = "cuMemcpyDtoH failed: " + CudaError(api, status);
        cleanup();
        return result;
    }
    result.content_match = std::memcmp(readback.data(), pattern.data(), pattern.size()) == 0;
    if (!result.content_match) {
        result.outcome = "failed";
        result.error = "destination content does not match the source pattern";
        cleanup();
        return result;
    }

    result.total_median_ms = Median(times);
    result.mib_per_s = MebibytesPerSecond(result.bytes, result.total_median_ms);
    result.success = true;
    result.outcome = "cuda-p2p-validated";
    cleanup();
    return result;
}

json::Value PeerVramToJson(const PeerVramResult& result, const std::string& build,
                           const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_bridge_peer_vram");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("attempted", result.attempted);
    root.Set("cuda_available", result.cuda_available);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("source_index", result.source_index);
    root.Set("source_name", result.source_name);
    root.Set("source_uuid", result.source_uuid);
    root.Set("source_cuda_uuid", result.source_cuda_uuid);
    root.Set("source_group", result.source_group);
    root.Set("source_cuda_device", result.source_cuda_device);
    root.Set("source_can_access_peer", result.source_can_access_peer);
    root.Set("destination_index", result.destination_index);
    root.Set("destination_name", result.destination_name);
    root.Set("destination_uuid", result.destination_uuid);
    root.Set("destination_cuda_uuid", result.destination_cuda_uuid);
    root.Set("destination_group", result.destination_group);
    root.Set("destination_cuda_device", result.destination_cuda_device);
    root.Set("destination_can_access_peer", result.destination_can_access_peer);
    root.Set("same_vulkan_device_group", result.same_vulkan_device_group);
    root.Set("mechanism", result.attempted ? "cuda-p2p" : "none");
    root.Set("pair_kind", result.attempted ? "cross-physical-device" : "none");
    root.Set("handle_type", result.attempted ? "CUDA_DEVICE_PTR" : "none");
    root.Set("iterations", result.iterations);
    root.Set("completed_iterations", result.completed_iterations);
    root.Set("warmup_iterations", result.warmup_iterations);
    root.Set("bytes", static_cast<double>(result.bytes));
    root.Set("total_median_ms", result.total_median_ms);
    root.Set("mib_per_s", result.mib_per_s);
    root.Set("content_match", result.content_match);
    root.Set("error", result.error);
    root.Set("note",
             "CUDA driver peer-VRAM probe. A validated result requires cuDeviceCanAccessPeer in both "
             "directions and an exact cuMemcpyPeer readback. No peer-VRAM path is claimed when CUDA "
             "reports access=0.");
    return root;
}

} // namespace vultra::bench
