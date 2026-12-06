#include "vultra/scheduler/partition.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace vultra::sched {
namespace {

std::vector<double> Normalize(std::span<const double> weights) {
    std::vector<double> clean;
    clean.reserve(weights.size());
    double sum = 0.0;
    for (const double w : weights) {
        const double v = (std::isfinite(w) && w > 0.0) ? w : 0.0;
        clean.push_back(v);
        sum += v;
    }
    if (sum <= 0.0) {
        const double equal = clean.empty() ? 0.0 : 1.0 / static_cast<double>(clean.size());
        for (double& v : clean) v = equal;
        return clean;
    }
    for (double& v : clean) v /= sum;
    return clean;
}

} // namespace

PartitionPlan PlanWeightedRows(std::span<const double> weights, uint32_t total_rows, uint32_t minimum_rows) {
    PartitionPlan plan;
    plan.total_rows = total_rows;
    plan.minimum_rows = minimum_rows;

    if (weights.empty()) {
        plan.error = "no GPUs to schedule";
        return plan;
    }
    if (total_rows == 0) {
        plan.error = "total_rows must be greater than zero";
        return plan;
    }

    const auto normalized = Normalize(weights);
    const uint32_t gpu_count = static_cast<uint32_t>(normalized.size());

    uint32_t effective_min = minimum_rows;
    if (effective_min == 0) effective_min = 1;
    if (total_rows < effective_min) effective_min = total_rows;
    if (gpu_count > 0 && effective_min > total_rows / gpu_count) {
        effective_min = std::max(1u, total_rows / gpu_count);
    }

    // If there are fewer rows than GPUs, give one row to the highest-weight GPUs
    // and leave the rest unused.
    if (total_rows < gpu_count) {
        std::vector<uint32_t> order(gpu_count);
        std::iota(order.begin(), order.end(), 0u);
        std::stable_sort(order.begin(), order.end(),
                         [&](uint32_t a, uint32_t b) { return normalized[a] > normalized[b]; });
        for (uint32_t i = 0; i < total_rows; ++i) {
            plan.tiles.push_back(Tile{order[i], i, 1});
        }
        plan.valid = ValidatePlan(plan);
        if (!plan.valid) plan.error = "internal partition validation failed";
        return plan;
    }

    std::vector<uint32_t> rows(gpu_count, effective_min);
    uint32_t remaining = total_rows - effective_min * gpu_count;

    std::vector<double> exact_extra(gpu_count);
    std::vector<uint32_t> extra(gpu_count, 0);
    uint32_t assigned = 0;
    for (uint32_t i = 0; i < gpu_count; ++i) {
        exact_extra[i] = static_cast<double>(remaining) * normalized[i];
        extra[i] = static_cast<uint32_t>(std::floor(exact_extra[i]));
        assigned += extra[i];
    }
    uint32_t leftover = remaining - assigned;
    std::vector<uint32_t> order(gpu_count);
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        const double fa = exact_extra[a] - std::floor(exact_extra[a]);
        const double fb = exact_extra[b] - std::floor(exact_extra[b]);
        if (fa != fb) return fa > fb;
        return normalized[a] > normalized[b];
    });
    for (uint32_t i = 0; i < leftover; ++i) {
        ++extra[order[i % gpu_count]];
    }

    uint32_t row_cursor = 0;
    for (uint32_t i = 0; i < gpu_count; ++i) {
        const uint32_t count = rows[i] + extra[i];
        if (count == 0) continue;
        plan.tiles.push_back(Tile{i, row_cursor, count});
        row_cursor += count;
    }

    plan.valid = ValidatePlan(plan);
    if (!plan.valid) plan.error = "internal partition validation failed";
    return plan;
}

std::vector<double> WeightsFromThroughput(std::span<const double> throughput, double minimum_fraction) {
    std::vector<double> values;
    values.reserve(throughput.size());
    double sum = 0.0;
    for (const double t : throughput) {
        if (std::isfinite(t) && t > 0.0) {
            values.push_back(t);
            sum += t;
        } else {
            values.push_back(0.0);
        }
    }
    if (sum <= 0.0) return {};

    const double floor_fraction = std::clamp(minimum_fraction, 0.0, 1.0 / static_cast<double>(values.size()));
    std::vector<double> weights(values.size(), 0.0);
    double weight_sum = 0.0;
    for (size_t i = 0; i < values.size(); ++i) {
        if (values[i] <= 0.0) continue;
        weights[i] = std::max(values[i] / sum, floor_fraction);
        weight_sum += weights[i];
    }
    for (double& w : weights) w = weight_sum > 0.0 ? w / weight_sum : 0.0;
    return weights;
}

bool ValidatePlan(const PartitionPlan& plan) {
    if (plan.tiles.empty() || plan.total_rows == 0) return false;
    uint32_t cursor = 0;
    for (const auto& tile : plan.tiles) {
        if (tile.row_count == 0) return false;
        if (tile.row_start != cursor) return false;
        if (tile.row_start + tile.row_count > plan.total_rows) return false;
        cursor += tile.row_count;
    }
    return cursor == plan.total_rows;
}

} // namespace vultra::sched
