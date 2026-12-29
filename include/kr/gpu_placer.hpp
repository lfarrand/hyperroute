#pragma once

#include "kr/placer.hpp"

namespace kr {

// Only this entry point can select the GPU. Use a fixed start count on each device.
struct GpuPlacerOptions {
    PlacerOptions placement;
    unsigned starts = 8;
    bool cpu_reference = false;
    std::string device;  // Exact device name. Use the system default on Metal if empty.
    // Keep the most recent route when its score becomes the best so far.
    std::function<void()> keep_route;
};

struct GpuPlacerResult {
    std::optional<PlacerBoard> board;
    PlacerRouteScore score;
    unsigned selected_start = 0;
    unsigned starts = 0;
    unsigned scored = 0;
    std::string device = "CPU";
    std::string driver = "none";
    std::string variant = "cpu-grid-lse";
    std::string fallback_reason;
    std::string error;
    std::string to_json() const;
};

// Supply the same deterministic router and rules for all starts. The scorer receives
// only legal boards. A routing failure or a new DRC violation excludes the start.
GpuPlacerResult place_board_gpu(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                const GpuPlacerOptions& options, const PlacerRouteScorer& scorer);

}  // namespace kr
