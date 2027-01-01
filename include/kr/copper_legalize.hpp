// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/cut_capacity.hpp"

#include <functional>
#include <optional>

namespace kr {
struct RelaxRescueOptions {
    cuts::Options cuts{};
    cuts::Nm trust_radius_nm = 100'000;
    cuts::Nm subdivide_um = 0;
    unsigned pbd_sweeps = 4, sqp_steps = 12, dual_sweeps = 512;
    // Limit the extra cut work per Board trial. The solver can still try an unchecked trial.
    cuts::Index cut_work_limit = 2'000'000;
};
struct RelaxRescueTelemetry {
    std::size_t relaxed_routed = 0, pbd_residual_pairs = 0, sqp_residual_pairs = 0;
    // Only a successful cut audit supplies a count. Zero means the audit found no overfull cuts.
    std::optional<std::size_t> cut_overfull_count;
    std::size_t legal_kept = 0, final_routed = 0;
    std::string json() const;
};
struct CopperLegalization {
    cuts::Layout layout;
    cuts::Audit audit;
    RelaxRescueTelemetry telemetry;
    bool certified = false;
};

// Exact copper tests on the standalone round-pad model. Connections count
// spanning-tree edges between physically connected pads, never dangling wires.
std::size_t copper_violations(const cuts::Layout&);
std::size_t copper_connections(const cuts::Layout&);
CopperLegalization legalize_copper(const cuts::Layout&, const RelaxRescueOptions& = {});

// Supply the router for one deterministic pass at the requested percentage.
// Return a complete trial in ORIGINAL rule units. The callback never receives
// the caller's live layout. A failed branch is removed before the strict pass.
using RelaxRoute = std::function<void(cuts::Layout&, unsigned clearance_percent)>;
bool run_relax_rescue_pipeline(cuts::Layout&, const RelaxRoute&, RelaxRescueTelemetry&,
                               const RelaxRescueOptions& = {});
struct Board;
struct RouterOptions;
struct RouteResult;

// Check the original rules and all pad groups before changing the route.
bool legalize_copper(const Board&, RouteResult&, const RouterOptions&, RelaxRescueTelemetry&,
                     const RelaxRescueOptions& = {});
void relax_rescue(const Board&, RouteResult&, const RouterOptions&, const RelaxRescueOptions& = {});
} // namespace kr
