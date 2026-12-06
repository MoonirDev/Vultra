#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace vultra::sched {

struct Tile {
    uint32_t gpu_index = 0;
    uint32_t row_start = 0;
    uint32_t row_count = 0;
};

struct PartitionPlan {
    std::vector<Tile> tiles;
    uint32_t total_rows = 0;
    uint32_t minimum_rows = 0;
    bool valid = false;
    std::string error;
};

// Distributes total_rows across GPUs according to normalized weights.
// Every participating GPU receives at least minimum_rows where possible;
// remainder rows are assigned by the largest-remainder method. The result is
// contiguous, covers all rows exactly once, and contains no empty tiles unless
// there are fewer rows than GPUs (then some GPUs are not used).
PartitionPlan PlanWeightedRows(std::span<const double> weights,
                               uint32_t total_rows,
                               uint32_t minimum_rows = 16);

// Converts measured throughput (arbitrary units) into scheduling weights.
// Invalid/non-positive samples are discarded; a floor fraction prevents a very
// slow device from receiving zero work. Returns an empty vector if all samples
// are invalid.
std::vector<double> WeightsFromThroughput(std::span<const double> throughput,
                                          double minimum_fraction = 0.05);

// Sanity checks a plan: contiguous coverage, exact sum, non-zero tiles.
bool ValidatePlan(const PartitionPlan& plan);

} // namespace vultra::sched
