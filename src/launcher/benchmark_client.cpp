#include "launcher/benchmark_client.hpp"

#include "vultra/core/json.hpp"
#include "vultra/core/report_names.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/paths.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <thread>

namespace vultra::launcher {
namespace {

BenchSideView ParseSide(const json::Value* value) {
    BenchSideView side;
    if (!value || !value->IsObject()) return side;
    side.executed = value->Find("executed") ? value->Find("executed")->AsBool(false) : false;
    if (const auto* v = value->Find("median_wall_ms")) side.median_wall_ms = v->AsDouble();
    if (const auto* v = value->Find("median_gpu_ms")) side.gpu_ms = v->AsDouble();
    if (const auto* v = value->Find("median_transfer_ms")) side.transfer_ms = v->AsDouble();
    if (const auto* v = value->Find("compose_ms")) side.compose_ms = v->AsDouble();
    if (const auto* v = value->Find("fps")) side.fps = v->AsDouble();
    if (const auto* v = value->Find("checksum")) side.checksum = v->AsString();
    if (const auto* samples = value->Find("samples"); samples && samples->IsArray()) {
        for (const auto& entry : samples->AsArray()) {
            if (!entry.IsObject()) continue;
            FrameSampleView sample;
            if (const auto* v = entry.Find("wall_ms")) sample.wall_ms = v->AsDouble();
            if (const auto* v = entry.Find("gpu_busy_ms")) sample.gpu_busy_ms = v->AsDouble();
            if (const auto* v = entry.Find("transfer_ms")) sample.transfer_ms = v->AsDouble();
            if (const auto* per_gpu = entry.Find("per_gpu_ms");
                per_gpu && per_gpu->IsArray()) {
                for (const auto& ms : per_gpu->AsArray()) {
                    sample.per_gpu_ms.push_back(ms.AsDouble());
                }
            }
            side.samples.push_back(std::move(sample));
        }
    }
    return side;
}

bool ParseGpuObject(const json::Value& gpu, GpuView* view) {
    if (!gpu.IsObject() || !view) return false;
    GpuView result;
    if (const auto* v = gpu.Find("index")) result.index = v->AsUInt32();
    if (const auto* v = gpu.Find("name")) result.name = v->AsString("Unnamed Vulkan device");
    if (const auto* v = gpu.Find("vendor")) result.vendor = v->AsString();
    if (const auto* v = gpu.Find("driver")) result.driver = v->AsString();
    if (const auto* v = gpu.Find("api_version")) result.api_version = v->AsString();
    if (const auto* v = gpu.Find("pci")) result.pci = v->AsString();
    if (const auto* v = gpu.Find("device_group")) result.group = v->AsString();
    if (const auto* v = gpu.Find("uuid")) result.uuid = v->AsString();
    if (const auto* v = gpu.Find("memory_bytes")) result.memory_bytes = v->AsUInt64();
    if (const auto* usable = gpu.Find("usable")) {
        result.usable = usable->AsBool();
        result.usable_known = true;
    } else if (const auto* selected = gpu.Find("selected")) {
        // Legacy reports only recorded "selected"; it is not a usability
        // signal. Keep the fallback but mark the state unknown so the UI does
        // not claim a usable GPU is unavailable.
        result.usable = selected->AsBool();
        result.usable_known = false;
    }
    if (const auto* v = gpu.Find("participated")) result.participated = v->AsBool();
    if (const auto* v = gpu.Find("discrete")) result.discrete = v->AsBool();
    if (const auto* v = gpu.Find("queue_summary")) result.queue_summary = v->AsString();
    if (const auto* features = gpu.Find("features"); features && features->IsArray()) {
        for (const auto& feature : features->AsArray()) {
            if (feature.IsString()) result.features.push_back(feature.AsString());
        }
    }
    *view = std::move(result);
    return true;
}

} // namespace

struct BenchmarkClient::Job {
    JobKind kind = JobKind::ListGpus;
    std::atomic<bool> done{false};
    platform::ProcessResult result;
    std::filesystem::path json_path;
};

void ViewModel::AddActivity(std::string line, size_t maximum) {
    activity.push_back(std::move(line));
    if (activity.size() > maximum) {
        activity.erase(activity.begin(), activity.begin() + static_cast<std::ptrdiff_t>(activity.size() - maximum));
    }
}

void ViewModel::SetStatus(std::string text, bool is_error) {
    status_message = std::move(text);
    status_is_error = is_error;
}

BenchmarkClient::~BenchmarkClient() {
    // Jobs run in detached threads; the process result is written to shared
    // storage and simply dropped if the launcher exits first.
    std::lock_guard lock(mutex_);
    job_.reset();
}

std::shared_ptr<BenchmarkClient::Job> BenchmarkClient::current_job() const {
    std::lock_guard lock(mutex_);
    return job_;
}

bool BenchmarkClient::busy() const {
    const auto job = current_job();
    if (!job) return false;
    return !job->done.load(std::memory_order_acquire);
}

std::string BenchmarkClient::label() const {
    const auto job = current_job();
    if (!job || job->done.load(std::memory_order_acquire)) return {};
    if (job->kind == JobKind::ListGpus) return "Scanning Vulkan devices";
    if (job->kind == JobKind::HostBridge) return "Running host bridge";
    if (job->kind == JobKind::HostMemoryBridge) return "Running shared-memory bridge";
    return "Running benchmark";
}

bool BenchmarkClient::Start(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
                            JobKind kind, std::string* error) {
    if (!platform::FileExists(executable)) {
        if (error) {
            *error = "vultra_bench.exe was not found next to the launcher (" + executable.string() +
                     "). Build the full project first.";
        }
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        if (job_ && !job_->done.load(std::memory_order_acquire)) {
            if (error) *error = "another benchmark process is still running";
            return false;
        }
    }

    auto job = std::make_shared<Job>();
    job->kind = kind;
    const std::string stem = ReportPrefixForJob(kind) + paths::TimestampForFilename();
    job->json_path = paths::BenchmarkDir() / (stem + ".json");
    for (int suffix = 1; platform::FileExists(job->json_path) && suffix < 1000; ++suffix) {
        job->json_path = paths::BenchmarkDir() / (stem + "-" + std::to_string(suffix) + ".json");
    }

    std::vector<std::wstring> final_args = arguments;
    final_args.push_back(L"--json");
    final_args.push_back(job->json_path.wstring());

    {
        std::lock_guard lock(mutex_);
        job_ = job;
    }

    const uint32_t timeout_ms = kind == JobKind::ListGpus ? 120000u : 2700000u;
    const auto working_directory = executable.parent_path();
    log::Write(log::Level::Info, "launcher",
               "starting " + executable.string() + " with JSON output " + job->json_path.string());
    std::thread([job, executable, final_args, working_directory, timeout_ms] {
        job->result = platform::RunProcess(executable, final_args, timeout_ms, working_directory);
        job->done.store(true, std::memory_order_release);
    }).detach();
    return true;
}

bool BenchmarkClient::StartListGpus(const std::filesystem::path& executable,
                                    const std::vector<std::wstring>& extra_args, std::string* error) {
    std::vector<std::wstring> args = extra_args;
    args.push_back(L"--list-gpus");
    return Start(executable, args, JobKind::ListGpus, error);
}

bool BenchmarkClient::StartBenchmark(const std::filesystem::path& executable,
                                     const std::vector<std::wstring>& extra_args, std::string* error) {
    std::vector<std::wstring> args = extra_args;
    args.push_back(L"--benchmark");
    args.push_back(L"all");
    return Start(executable, args, JobKind::Benchmark, error);
}

bool BenchmarkClient::StartHostBridge(const std::filesystem::path& executable,
                                      const std::vector<std::wstring>& extra_args, std::string* error) {
    std::vector<std::wstring> args = extra_args;
    args.push_back(L"--bridge-host");
    return Start(executable, args, JobKind::HostBridge, error);
}

bool BenchmarkClient::StartHostMemoryBridge(const std::filesystem::path& executable,
                                            const std::vector<std::wstring>& extra_args, std::string* error) {
    std::vector<std::wstring> args = extra_args;
    args.push_back(L"--bridge-host-memory");
    return Start(executable, args, JobKind::HostMemoryBridge, error);
}

bool BenchmarkClient::Poll(JobOutcome* outcome) {
    std::shared_ptr<Job> job;
    {
        std::lock_guard lock(mutex_);
        if (!job_ || !job_->done.load(std::memory_order_acquire)) return false;
        job = job_;
        job_.reset();
    }
    if (!outcome) return true;
    outcome->kind = job->kind;
    outcome->process = job->result;
    outcome->json_path = job->json_path;
    if (platform::FileExists(job->json_path)) {
        outcome->json_text = platform::ReadTextFile(job->json_path);
        if (!outcome->json_text) outcome->json_error = "the benchmark report could not be read";
    } else {
        outcome->json_error = "the benchmark process did not write a JSON report";
    }
    return true;
}

bool ParseGpuList(const std::string& text, std::vector<GpuView>* gpus, std::string* error) {
    if (!gpus) return false;
    std::string parse_error;
    const auto parsed = json::Parse(text, &parse_error);
    if (!parsed || !parsed->IsObject()) {
        if (error) *error = "invalid GPU JSON: " + parse_error;
        return false;
    }
    const auto* array = parsed->Find("gpus");
    if (!array || !array->IsArray()) {
        if (error) *error = "GPU JSON has no 'gpus' array";
        return false;
    }
    std::vector<GpuView> result;
    for (const auto& entry : array->AsArray()) {
        GpuView view;
        if (ParseGpuObject(entry, &view)) result.push_back(std::move(view));
    }
    if (result.empty()) {
        if (error) *error = "no Vulkan devices were reported";
        return false;
    }
    *gpus = std::move(result);
    return true;
}

bool ParseBenchmarkReport(const std::string& text, BenchmarkSummaryView* summary, std::string* error) {
    if (!summary) return false;
    std::string parse_error;
    const auto parsed = json::Parse(text, &parse_error);
    if (!parsed || !parsed->IsObject()) {
        if (error) *error = "invalid benchmark JSON: " + parse_error;
        return false;
    }
    BenchmarkSummaryView result;
    result.available = true;
    if (const auto* v = parsed->Find("schema")) result.schema = v->AsUInt32();
    if (const auto* v = parsed->Find("build")) result.build = v->AsString();
    if (const auto* v = parsed->Find("timestamp")) result.timestamp = v->AsString();
    if (const auto* host = parsed->Find("host"); host && host->IsObject()) {
        if (const auto* v = host->Find("name")) result.host = v->AsString();
        if (const auto* v = host->Find("cpu")) result.cpu = v->AsString();
        if (const auto* v = host->Find("os")) result.os = v->AsString();
    }
    bool has_multi_request = false;
    if (const auto* v = parsed->Find("multi_gpu_requested")) {
        result.multi_gpu_requested = v->AsBool();
        has_multi_request = true;
    }
    if (const auto* workload = parsed->Find("workload"); workload && workload->IsObject()) {
        result.workload.recorded = true;
        if (const auto* v = workload->Find("width")) result.workload.width = v->AsUInt32();
        if (const auto* v = workload->Find("height")) result.workload.height = v->AsUInt32();
        if (const auto* v = workload->Find("iterations")) result.workload.iterations = v->AsUInt32();
        if (const auto* v = workload->Find("compute_passes")) result.workload.compute_passes = v->AsUInt32();
        if (const auto* v = workload->Find("render_passes")) result.workload.render_passes = v->AsUInt32();
        if (const auto* v = workload->Find("render_layers")) result.workload.render_layers = v->AsUInt32();
        if (const auto* v = workload->Find("seed")) result.workload.seed = v->AsUInt32();
    }
    // A report without the current schema/workload/multi-GPU fields cannot be
    // distinguished from the old false-validation reports. Never claim it is
    // validated; the UI labels it legacy instead.
    result.legacy_report = result.schema < 2 || !has_multi_request || !result.workload.recorded;
    if (const auto* v = parsed->Find("validation_note")) result.validation_note = v->AsString();
    if (const auto* v = parsed->Find("validation_requested"); v && v->AsBool()) {
        if (result.validation_note.empty()) result.validation_note = "requested";
        else result.validation_note = "requested; " + result.validation_note;
    }

    if (const auto* gpus = parsed->Find("gpus"); gpus && gpus->IsArray()) {
        for (const auto& entry : gpus->AsArray()) {
            GpuView view;
            if (ParseGpuObject(entry, &view)) result.gpus.push_back(std::move(view));
        }
    }

    const auto* benchmarks = parsed->Find("benchmarks");
    if (!benchmarks || !benchmarks->IsArray()) {
        if (error) *error = "benchmark JSON has no 'benchmarks' array";
        return false;
    }
    for (const auto& entry : benchmarks->AsArray()) {
        if (!entry.IsObject()) continue;
        BenchView view;
        if (const auto* v = entry.Find("kind")) view.kind = v->AsString();
        if (const auto* v = entry.Find("status")) view.status = v->AsString();
        if (const auto* v = entry.Find("message")) view.message = v->AsString();
        if (const auto* v = entry.Find("success")) view.success = v->AsBool();
        if (const auto* v = entry.Find("distributed")) view.distributed = v->AsBool();
        if (const auto* v = entry.Find("distributed_validated")) view.distributed_validated = v->AsBool();
        if (const auto* v = entry.Find("speedup")) view.speedup = v->AsDouble();
        if (const auto* v = entry.Find("mismatched_pixels")) view.mismatched_pixels = v->AsUInt64();
        view.single = ParseSide(entry.Find("single"));
        view.multi = ParseSide(entry.Find("multi"));
        if (const auto* weights = entry.Find("weights"); weights && weights->IsArray()) {
            for (const auto& weight : weights->AsArray()) view.weights.push_back(weight.AsDouble());
        }
        if (const auto* tiles = entry.Find("tiles"); tiles && tiles->IsArray()) {
            for (const auto& tile : tiles->AsArray()) {
                const uint32_t gpu = tile.Find("gpu_index") ? tile.Find("gpu_index")->AsUInt32() : 0;
                const uint32_t start = tile.Find("row_start") ? tile.Find("row_start")->AsUInt32() : 0;
                const uint32_t count = tile.Find("row_count") ? tile.Find("row_count")->AsUInt32() : 0;
                view.tiles.push_back("GPU " + std::to_string(gpu) + ": rows " + std::to_string(start) + "-" +
                                     std::to_string(start + count) + " (" + std::to_string(count) + " rows)");
            }
        }
        result.results.push_back(std::move(view));
    }

    if (const auto* summary_value = parsed->Find("summary"); summary_value && summary_value->IsObject()) {
        if (const auto* v = summary_value->Find("all_valid")) result.all_valid = v->AsBool();
        if (const auto* v = summary_value->Find("distributed_validated")) result.distributed_validated = v->AsBool();
        if (const auto* v = summary_value->Find("multi_gpu_requested")) {
            result.multi_gpu_requested = v->AsBool();
        }
    } else {
        result.legacy_report = true;
    }
    for (auto& view : result.results) {
        view.multi_gpu_requested = result.multi_gpu_requested;
        view.legacy_report = result.legacy_report;
    }
    *summary = std::move(result);
    return true;
}

bool ParseHostBridgeReport(const std::string& text, HostBridgeView* view, std::string* error) {
    if (!view) return false;
    std::string parse_error;
    const auto parsed = json::Parse(text, &parse_error);
    if (!parsed || !parsed->IsObject()) {
        if (error) *error = "invalid host bridge JSON: " + parse_error;
        return false;
    }
    const auto* tool = parsed->Find("tool");
    if (!tool || tool->AsString() != "vultra_bridge_host") {
        if (error) *error = "not a Vultra host bridge report";
        return false;
    }
    const auto* schema = parsed->Find("schema");
    if (!schema || schema->AsUInt32() == 0) {
        if (error) *error = "host bridge report has no schema";
        return false;
    }
    HostBridgeView result;
    result.available = true;
    if (const auto* v = parsed->Find("timestamp")) result.timestamp = v->AsString();
    if (const auto* v = parsed->Find("source_index")) result.source_index = v->AsUInt32();
    if (const auto* v = parsed->Find("source_name")) result.source_name = v->AsString();
    if (const auto* v = parsed->Find("destination_index")) result.destination_index = v->AsUInt32();
    if (const auto* v = parsed->Find("destination_name")) result.destination_name = v->AsString();
    if (const auto* v = parsed->Find("bytes")) result.bytes = v->AsUInt64();
    if (const auto* v = parsed->Find("iterations")) result.iterations = v->AsUInt32();
    if (const auto* v = parsed->Find("content_match")) result.content_match = v->AsBool();
    if (const auto* v = parsed->Find("validation_enabled")) result.validation_enabled = v->AsBool();
    if (const auto* v = parsed->Find("readback_median_ms")) result.readback_ms = v->AsDouble();
    if (const auto* v = parsed->Find("upload_median_ms")) result.upload_ms = v->AsDouble();
    if (const auto* v = parsed->Find("host_copy_median_ms")) result.host_copy_ms = v->AsDouble();
    if (const auto* v = parsed->Find("total_median_ms")) result.total_ms = v->AsDouble();
    if (const auto* v = parsed->Find("mib_per_s")) result.mib_per_s = v->AsDouble();
    if (const auto* v = parsed->Find("outcome")) result.outcome = v->AsString();
    if (const auto* v = parsed->Find("error")) result.error = v->AsString();
    *view = std::move(result);
    return true;
}

bool ParseHostMemoryBridgeReport(const std::string& text, HostMemoryBridgeView* view, std::string* error) {
    if (!view) return false;
    std::string parse_error;
    const auto parsed = json::Parse(text, &parse_error);
    if (!parsed || !parsed->IsObject()) {
        if (error) *error = "invalid shared-host-memory JSON: " + parse_error;
        return false;
    }
    const auto* tool = parsed->Find("tool");
    if (!tool || tool->AsString() != "vultra_bridge_host_memory") {
        if (error) *error = "not a Vultra shared-host-memory report";
        return false;
    }
    const auto* schema = parsed->Find("schema");
    if (!schema || schema->AsUInt32() != 1) {
        if (error) *error = "unsupported shared-host-memory report schema";
        return false;
    }
    const auto* mechanism = parsed->Find("mechanism");
    const auto* pair_kind = parsed->Find("pair_kind");
    const auto* handle_type = parsed->Find("handle_type");
    const auto* attempted = parsed->Find("attempted");
    if (!mechanism || !pair_kind || !handle_type || !attempted) {
        if (error) *error = "shared-host-memory report is missing identity fields";
        return false;
    }
    const bool attempted_value = attempted->AsBool();
    const std::string mechanism_value = mechanism->AsString();
    const std::string pair_value = pair_kind->AsString();
    const std::string handle_value = handle_type->AsString();
    const bool identity_ok =
        attempted_value
            ? (mechanism_value == "shared-host-memory" && pair_value == "cross-physical-device" &&
               handle_value == "HOST_ALLOCATION")
            : (mechanism_value == "none" && pair_value == "none" && handle_value == "none");
    if (!identity_ok) {
        if (error) *error = "shared-host-memory report has inconsistent identity fields";
        return false;
    }
    HostMemoryBridgeView result;
    result.available = true;
    result.success = attempted_value && parsed->Find("success") && parsed->Find("success")->AsBool();
    if (const auto* v = parsed->Find("timestamp")) result.timestamp = v->AsString();
    if (const auto* v = parsed->Find("source_index")) result.source_index = v->AsUInt32();
    if (const auto* v = parsed->Find("source_name")) result.source_name = v->AsString();
    if (const auto* v = parsed->Find("destination_index")) result.destination_index = v->AsUInt32();
    if (const auto* v = parsed->Find("destination_name")) result.destination_name = v->AsString();
    if (const auto* v = parsed->Find("bytes")) result.bytes = v->AsUInt64();
    if (const auto* v = parsed->Find("iterations")) result.iterations = v->AsUInt32();
    if (const auto* v = parsed->Find("completed_iterations")) result.completed_iterations = v->AsUInt32();
    if (const auto* v = parsed->Find("content_match")) result.content_match = v->AsBool();
    if (const auto* v = parsed->Find("host_content_match")) result.host_content_match = v->AsBool();
    if (const auto* v = parsed->Find("destination_content_match")) result.destination_content_match = v->AsBool();
    if (const auto* v = parsed->Find("validation_enabled")) result.validation_enabled = v->AsBool();
    if (const auto* v = parsed->Find("host_alignment")) result.host_alignment = v->AsUInt64();
    if (const auto* v = parsed->Find("source_memory_type")) result.source_memory_type = v->AsUInt32();
    if (const auto* v = parsed->Find("destination_memory_type")) result.destination_memory_type = v->AsUInt32();
    if (const auto* v = parsed->Find("write_median_ms")) result.write_ms = v->AsDouble();
    if (const auto* v = parsed->Find("read_median_ms")) result.read_ms = v->AsDouble();
    if (const auto* v = parsed->Find("total_median_ms")) result.total_ms = v->AsDouble();
    if (const auto* v = parsed->Find("mib_per_s")) result.mib_per_s = v->AsDouble();
    if (const auto* v = parsed->Find("outcome")) result.outcome = v->AsString();
    if (const auto* v = parsed->Find("error")) result.error = v->AsString();
    *view = std::move(result);
    return true;
}

std::string FormatBytes(uint64_t bytes) {
    const double gib = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    char buffer[64];
    if (gib >= 1.0) {
        std::snprintf(buffer, sizeof(buffer), "%.1f GiB", gib);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.0f MiB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    return buffer;
}

std::string FormatDurationMs(double ms) {
    char buffer[64];
    if (ms >= 1000.0) {
        std::snprintf(buffer, sizeof(buffer), "%.2f s", ms / 1000.0);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.2f ms", ms);
    }
    return buffer;
}

} // namespace vultra::launcher
