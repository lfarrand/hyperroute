#pragma once
// Internal: static obstacles (pads, keepouts, fixed copper, board edge) and a
// bucketed spatial index over them. Shared by the router and the verifier.

#include <algorithm>
#include <cstdint>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr::detail {

struct StaticItem {
    enum class Kind { Pad, Keepout, FixedCopper, Edge, ViaKeepout };
    Kind kind = Kind::Pad;
    int layer = -1;        // -1 = all layers
    int net = -1;          // owning net, -1 = none (blocks every net)
    double clearance = 0;  // clearance of the owning net (0 for edge/keepout)
    bool multilayer = false;
    double drill = 0;      // > 0: this item is the drilled hole of an existing via
    Shape shape;
};

// Effective clearance of a net: the board-wide floor, plus the safety margin.
double net_clearance(const Board& b, int net, const RouterOptions& opt);

// Options with the safety margin folded into the edge and hole rules. Copper clearances get
// it inside net_clearance(); apply this exactly once at each public entry point.
RouterOptions with_margin(const RouterOptions& opt);

std::vector<StaticItem> build_static_items(const Board& b, const RouterOptions& opt);

// verify_routes() with options that already include the safety margin.
std::vector<Violation> verify_routes_raw(const Board& b, const RouteResult& r, const RouterOptions& opt);

class SpatialIndex {
public:
    void build(const std::vector<Box>& boxes, double bucket);
    // Calls f(i) once for every item whose box may intersect `q`.
    template <class F>
    void query(const Box& q, F&& f) const {
        if (boxes_.empty() || q.empty()) return;
        int x0 = cx(q.x0), x1 = cx(q.x1), y0 = cy(q.y0), y1 = cy(q.y1);
        if (++stamp_ == 0) {  // wrapped: clear stale marks
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1;
        }
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const auto& cell = cells_[static_cast<std::size_t>(y) * nx_ + x];
                for (int i : cell) {
                    if (seen_[i] == stamp_) continue;
                    seen_[i] = stamp_;
                    const Box& b = boxes_[i];
                    if (b.x1 < q.x0 || b.x0 > q.x1 || b.y1 < q.y0 || b.y0 > q.y1) continue;
                    f(i);
                }
            }
    }

private:
    std::vector<Box> boxes_;
    std::vector<std::vector<int>> cells_;
    mutable std::vector<uint32_t> seen_;
    mutable uint32_t stamp_ = 0;
    Box area_;
    double bucket_ = 1;
    int nx_ = 1, ny_ = 1;
    int cx(double x) const;
    int cy(double y) const;
};

}  // namespace kr::detail
