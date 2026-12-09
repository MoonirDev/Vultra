#include "launcher/report_history.hpp"

#include "vultra/core/paths.hpp"
#include "vultra/core/report_names.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace vultra::launcher {
namespace {

bool AllDigits(const std::string& text, size_t offset, size_t count) {
    if (offset + count > text.size()) return false;
    for (size_t i = 0; i < count; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(text[offset + i]))) return false;
    }
    return true;
}

} // namespace

std::string ReportDisplayTimestamp(const std::string& file_name) {
    constexpr const char* kBenchmarkPrefix = "benchmark-";
    const std::string prefix = kBenchmarkPrefix;
    if (file_name.size() >= prefix.size() + 15 &&
        file_name.compare(0, prefix.size(), prefix) == 0 &&
        file_name[prefix.size() + 8] == '-' && AllDigits(file_name, prefix.size(), 8) &&
        AllDigits(file_name, prefix.size() + 9, 6)) {
        const size_t start = prefix.size();
        return file_name.substr(start, 4) + "-" + file_name.substr(start + 4, 2) + "-" +
               file_name.substr(start + 6, 2) + " " + file_name.substr(start + 9, 2) + ":" +
               file_name.substr(start + 11, 2) + ":" + file_name.substr(start + 13, 2);
    }
    return file_name;
}

std::string DescribeWorkload(const WorkloadView& workload) {
    if (!workload.recorded) return "legacy workload";
    return std::to_string(workload.width) + "x" + std::to_string(workload.height) + ", " +
           std::to_string(workload.iterations) + " iter, " +
           std::to_string(workload.compute_passes) + " compute / " +
           std::to_string(workload.render_passes) + " render";
}

std::vector<ReportHistoryEntry> DiscoverBenchmarkReports(
    const std::filesystem::path& directory, size_t limit) {
    std::vector<ReportHistoryEntry> entries;
    if (limit == 0) return entries;
    const auto reports = paths::FindReportsByPrefix(
        directory, reports::Prefix(reports::Kind::Benchmark));
    entries.reserve(std::min(reports.size(), limit));
    for (const auto& report : reports) {
        if (entries.size() >= limit) break;
        ReportHistoryEntry entry;
        entry.path = report.string();
        entry.file_name = report.filename().string();
        entry.timestamp = ReportDisplayTimestamp(entry.file_name);
        entries.push_back(std::move(entry));
    }
    return entries;
}

void MarkSelectedReport(std::vector<ReportHistoryEntry>* entries,
                        const std::string& selected_path) {
    if (entries == nullptr) return;
    for (auto& entry : *entries) {
        entry.selected = !selected_path.empty() && entry.path == selected_path;
    }
}

} // namespace vultra::launcher
