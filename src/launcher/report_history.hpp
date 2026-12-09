#pragma once

#include "launcher/model.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace vultra::launcher {

// The launcher keeps a bounded history so a large benchmark directory does not
// make startup or the Benchmark page unbounded.
constexpr size_t kMaxReportHistory = 10;

// Discovers benchmark-*.json reports newest-first and derives a display
// timestamp from the filename. JSON parsing is intentionally left to the
// caller so discovery stays cheap and unit-testable without report fixtures.
std::vector<ReportHistoryEntry> DiscoverBenchmarkReports(
    const std::filesystem::path& directory,
    size_t limit = kMaxReportHistory);

// Converts benchmark-YYYYMMDD-HHMMSS.json to YYYY-MM-DD HH:MM:SS. Unknown
// names are returned unchanged.
std::string ReportDisplayTimestamp(const std::string& file_name);

std::string DescribeWorkload(const WorkloadView& workload);

// Marks exactly the entry whose path matches selected_path.
void MarkSelectedReport(std::vector<ReportHistoryEntry>* entries,
                        const std::string& selected_path);

} // namespace vultra::launcher
