// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace kr {

struct Board;
struct RouterOptions;

struct EstimateRange {
    double low, point, high;
};

// Byte counts before search. Paged pools use the scratch planner's working
// set. Worker counts include contexts that can remain idle throughout a run.
struct EstimateStorage {
    int workers, nets;
    std::size_t pads;
    bool paged;
    std::uint64_t grid_bytes, scratch_bytes, heuristic_bytes;

    // Replay a storage probe without loading the board or running the router.
    EstimateRange peak_mib(std::int64_t cells, int layers, double pitch_um, double time_limit_s = 0) const;
};

struct RouteResourceEstimate {
    int cols, rows, layers;
    std::int64_t cells, connections;
    double grid_um;
    EstimateRange peak_mib, seconds;
    bool out_of_domain, low_confidence;
    EstimateStorage storage{};
    static constexpr std::string_view demos = "pc/0038";
    static constexpr std::string_view krt = "krt-boards/0032";
};

// Use the board after applying project rule floors. Throws std::invalid_argument
// for invalid grid inputs. No route search or cell storage is required.
RouteResourceEstimate estimate_route_resources(const Board& board, const RouterOptions& options);
std::string estimate_json(const RouteResourceEstimate& estimate);
std::string estimate_text(const RouteResourceEstimate& estimate);

}  // namespace kr
