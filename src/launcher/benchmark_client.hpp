#pragma once

#include "launcher/model.hpp"

#include "vultra/core/platform.hpp"
#include "vultra/core/report_names.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace vultra::launcher {

enum class JobKind { ListGpus, Benchmark, HostBridge, HostMemoryBridge };

inline vultra::reports::Kind ReportKindForJob(JobKind kind) {
    switch (kind) {
    case JobKind::ListGpus:
        return vultra::reports::Kind::GpuList;
    case JobKind::HostBridge:
        return vultra::reports::Kind::HostBridge;
    case JobKind::HostMemoryBridge:
        return vultra::reports::Kind::HostMemoryBridge;
    case JobKind::Benchmark:
        break;
    }
    return vultra::reports::Kind::Benchmark;
}

inline std::string ReportPrefixForJob(JobKind kind) {
    return std::string(vultra::reports::Prefix(ReportKindForJob(kind)));
}

struct JobOutcome {
    JobKind kind = JobKind::ListGpus;
    platform::ProcessResult process;
    std::filesystem::path json_path;
    std::optional<std::string> json_text;
    std::string json_error;
};

// Runs vultra_bench.exe on a background thread so the launcher stays
// responsive and a GPU/driver crash cannot take down the UI.
class BenchmarkClient {
public:
    BenchmarkClient() = default;
    ~BenchmarkClient();
    BenchmarkClient(const BenchmarkClient&) = delete;
    BenchmarkClient& operator=(const BenchmarkClient&) = delete;

    bool StartListGpus(const std::filesystem::path& executable, const std::vector<std::wstring>& extra_args,
                       std::string* error);
    bool StartBenchmark(const std::filesystem::path& executable, const std::vector<std::wstring>& extra_args,
                        std::string* error);
    bool StartHostBridge(const std::filesystem::path& executable, const std::vector<std::wstring>& extra_args,
                         std::string* error);
    bool StartHostMemoryBridge(const std::filesystem::path& executable,
                               const std::vector<std::wstring>& extra_args, std::string* error);

    bool busy() const;
    std::string label() const;
    bool Poll(JobOutcome* outcome);

private:
    struct Job;
    std::shared_ptr<Job> current_job() const;
    bool Start(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments, JobKind kind,
               std::string* error);

    mutable std::mutex mutex_;
    std::shared_ptr<Job> job_;
};

// Parsers for the JSON reports emitted by vultra_bench.
bool ParseGpuList(const std::string& text, std::vector<GpuView>* gpus, std::string* error);
bool ParseBenchmarkReport(const std::string& text, BenchmarkSummaryView* summary, std::string* error);
bool ParseHostBridgeReport(const std::string& text, HostBridgeView* view, std::string* error);
bool ParseHostMemoryBridgeReport(const std::string& text, HostMemoryBridgeView* view, std::string* error);

std::string FormatBytes(uint64_t bytes);
std::string FormatDurationMs(double ms);

} // namespace vultra::launcher
