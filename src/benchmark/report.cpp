#include "vultra/benchmark/report.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/version.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::bench {
namespace {

json::Value IterationToJson(const IterationSample& sample) {
    json::Value value = json::Value::Object{};
    value.Set("wall_ms", sample.wall_ms);
    value.Set("gpu_busy_ms", sample.gpu_busy_ms);
    value.Set("transfer_ms", sample.transfer_ms);
    json::Value per_gpu = json::Value::Array{};
    for (const double ms : sample.per_gpu_ms) per_gpu.Push(ms);
    value.Set("per_gpu_ms", std::move(per_gpu));
    value.Set("checksum", json::HexU64(sample.checksum));
    return value;
}

json::Value RunSideToJson(const RunSide& side) {
    json::Value value = json::Value::Object{};
    value.Set("label", side.label);
    value.Set("executed", side.executed);
    value.Set("median_wall_ms", side.median_wall_ms);
    value.Set("median_gpu_ms", side.median_gpu_ms);
    value.Set("median_transfer_ms", side.median_transfer_ms);
    value.Set("compose_ms", side.compose_ms);
    value.Set("fps", side.Fps());
    value.Set("checksum", json::HexU64(side.checksum));
    json::Value samples = json::Value::Array{};
    for (const auto& sample : side.samples) samples.Push(IterationToJson(sample));
    value.Set("samples", std::move(samples));
    return value;
}

std::string RegistryString(const wchar_t* subkey, const wchar_t* name) {
#ifdef _WIN32
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, subkey, 0, KEY_READ, &key) != ERROR_SUCCESS) return {};
    wchar_t buffer[512];
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    std::string result;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        const size_t chars = size / sizeof(wchar_t);
        std::wstring text(buffer, chars > 0 ? chars - 1 : 0);
        const int utf8_size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                                  nullptr, 0, nullptr, nullptr);
        if (utf8_size > 0) {
            result.resize(static_cast<size_t>(utf8_size));
            WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), utf8_size,
                                nullptr, nullptr);
        }
    }
    RegCloseKey(key);
    return result;
#else
    (void)subkey;
    (void)name;
    return {};
#endif
}

} // namespace

std::string HostName() {
#ifdef _WIN32
    wchar_t buffer[256];
    DWORD size = static_cast<DWORD>(std::size(buffer));
    if (GetComputerNameW(buffer, &size)) {
        const int utf8_size =
            WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(size), nullptr, 0, nullptr, nullptr);
        std::string result(static_cast<size_t>(std::max(0, utf8_size)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(size), result.data(), utf8_size, nullptr, nullptr);
        return result;
    }
#endif
    return "unknown";
}

std::string HostCpu() {
    std::string cpu = RegistryString(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
    if (!cpu.empty()) return cpu;
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return "CPU (" + std::to_string(info.dwNumberOfProcessors) + " logical processors)";
#else
    return "unknown";
#endif
}

std::string HostOs() {
    std::string name = RegistryString(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName");
    std::string version = RegistryString(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion");
    std::string build = RegistryString(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber");
    if (name.empty()) name = "Windows";
    // Windows 11 still reports ProductName "Windows 10" for compatibility.
    // Build 22000 is the first Windows 11 build; label it accurately.
    const long build_number = build.empty() ? 0 : std::strtol(build.c_str(), nullptr, 10);
    if (build_number >= 22000 && name.rfind("Windows 10", 0) == 0) {
        name = "Windows 11" + name.substr(10);
    }
    std::string result = name;
    if (!version.empty()) result += " " + version;
    if (!build.empty()) result += " (build " + build + ")";
    return result;
}

std::string UtcTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    gmtime_s(&tm, &time);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
    return os.str();
}

GpuRunInfo MakeGpuRunInfo(const gpu::GpuInfo& info, bool selected) {
    GpuRunInfo result;
    result.index = info.index;
    result.name = info.name;
    result.vendor = info.vendor_name;
    result.driver = info.DriverVersionString();
    result.api_version = info.ApiVersionString();
    result.uuid = info.UuidString();
    result.pci = info.PciSummary();
    result.device_group = info.GroupSummary();
    result.memory_bytes = info.device_local_memory;
    result.selected = selected;
    result.discrete = info.is_discrete();
    return result;
}

json::Value BenchmarkResult::ToJson() const {
    json::Value value = json::Value::Object{};
    value.Set("kind", kind);
    value.Set("success", success);
    value.Set("status", status);
    value.Set("message", message);
    value.Set("width", width);
    value.Set("height", height);
    value.Set("distributed", distributed);
    value.Set("distributed_validated", distributed_validated);
    value.Set("single", RunSideToJson(single));
    value.Set("multi", RunSideToJson(multi));
    value.Set("speedup", speedup);
    value.Set("mismatched_pixels", static_cast<double>(mismatched_pixels));
    value.Set("reference_gpu", reference_gpu);
    json::Value weight_array = json::Value::Array{};
    for (const double w : weights) weight_array.Push(w);
    value.Set("weights", std::move(weight_array));
    json::Value tile_array = json::Value::Array{};
    for (const auto& tile : tiles) {
        json::Value t = json::Value::Object{};
        t.Set("gpu_index", tile.gpu_index);
        t.Set("row_start", tile.row_start);
        t.Set("row_count", tile.row_count);
        tile_array.Push(std::move(t));
    }
    value.Set("tiles", std::move(tile_array));
    return value;
}

bool SuiteResult::distributed_validated() const {
    if (!multi_gpu_requested) return false;
    bool any = false;
    for (const auto& result : benchmarks) {
        if (result.status == "skipped" || result.status == "not-run") continue;
        any = true;
        if (!result.distributed_validated) return false;
    }
    return any;
}

bool SuiteResult::all_valid() const {
    bool any = false;
    for (const auto& result : benchmarks) {
        if (result.status == "skipped" || result.status == "not-run") continue;
        any = true;
        if (!result.success) return false;
        if (multi_gpu_requested && !result.distributed_validated) return false;
    }
    return any;
}

const BenchmarkResult* SuiteResult::Find(std::string_view kind) const {
    for (const auto& result : benchmarks) {
        if (result.kind == kind) return &result;
    }
    return nullptr;
}

json::Value SuiteResult::ToJson() const {
    json::Value root = json::Value::Object{};
    root.Set("schema", 1);
    root.Set("tool", "vultra_bench");
    root.Set("version", tool_version);
    root.Set("build", build);
    root.Set("timestamp", timestamp_utc);
    root.Set("validation_requested", validation_requested);
    root.Set("validation_note", validation_note);
    root.Set("multi_gpu_requested", multi_gpu_requested);

    json::Value workload = json::Value::Object{};
    workload.Set("width", width);
    workload.Set("height", height);
    workload.Set("iterations", iterations);
    workload.Set("compute_passes", compute_passes);
    workload.Set("render_passes", render_passes);
    workload.Set("render_layers", render_layers);
    workload.Set("seed", seed);
    root.Set("workload", std::move(workload));

    json::Value host = json::Value::Object{};
    host.Set("name", host_name);
    host.Set("cpu", cpu);
    host.Set("os", os);
    root.Set("host", std::move(host));

    json::Value gpu_array = json::Value::Array{};
    for (const auto& gpu : gpus) {
        json::Value g = json::Value::Object{};
        g.Set("index", gpu.index);
        g.Set("name", gpu.name);
        g.Set("vendor", gpu.vendor);
        g.Set("driver", gpu.driver);
        g.Set("api_version", gpu.api_version);
        g.Set("uuid", gpu.uuid);
        g.Set("pci", gpu.pci);
        g.Set("device_group", gpu.device_group);
        g.Set("memory_bytes", static_cast<double>(gpu.memory_bytes));
        g.Set("selected", gpu.selected);
        g.Set("discrete", gpu.discrete);
        gpu_array.Push(std::move(g));
    }
    root.Set("gpus", std::move(gpu_array));

    json::Value benchmark_array = json::Value::Array{};
    for (const auto& result : benchmarks) benchmark_array.Push(result.ToJson());
    root.Set("benchmarks", std::move(benchmark_array));

    json::Value summary = json::Value::Object{};
    summary.Set("all_valid", all_valid());
    summary.Set("multi_gpu_requested", multi_gpu_requested);
    summary.Set("distributed_validated", distributed_validated());
    if (const auto* compute = Find("compute")) {
        summary.Set("compute_success", compute->success);
        summary.Set("compute_status", compute->status);
        summary.Set("compute_speedup", compute->speedup);
    }
    if (const auto* render = Find("render")) {
        summary.Set("render_success", render->success);
        summary.Set("render_status", render->status);
        summary.Set("render_speedup", render->speedup);
    }
    root.Set("summary", std::move(summary));

    return root;
}

} // namespace vultra::bench
