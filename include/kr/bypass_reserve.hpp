// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Early reservation of both paths of a local bypass capacitor (plan item 205).
//
// The ordinary route is the control. If a decoupling loop with
// `reserve_before_routing` misses its limit there, connect its two supply pads
// and its two return pads first, hold that copper, and route the board again.
// Keep the trial only if every check passes. Otherwise the control stays as it is.
// A length limit says nothing about impedance or stability.

#include <functional>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"
#include "kr/sense_tap.hpp"

namespace kr {

// The search for one reservation uses one thread and this many expansions at most.
inline constexpr long long kBypassReserveExpansions = 2'000'000;

struct BypassCopper {
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
};

struct BypassReservation {
    bool ok = false;
    std::string reason;     // Why no copper was reserved.
    BypassCopper copper;    // Both paths, or empty.
    double loop_mm = 0.0;   // Supply path, return path and via barrels.
    long long expansions = 0;
};

enum class BypassOutcome {
    Compliant,      // The board already met the limit. No trial ran.
    Kept,
    ReserveFailed,  // A path failed. Both paths were released.
    Rejected,       // A check on the complete trial failed.
};

const char* bypass_outcome_name(BypassOutcome outcome);

struct BypassTrial {
    std::string loop;
    BypassOutcome outcome = BypassOutcome::Compliant;
    std::string reason;             // Empty for a loop that is compliant or kept.
    double limit_mm = 0.0;
    double before_mm = 0.0;         // 0 if a path is open.
    double reserved_mm = 0.0;       // 0 if a path was not found.
    double after_mm = 0.0;          // 0 if the trial was not measured.
    long long reserve_expansions = 0;
    long long trial_expansions = 0;
};

std::string format_bypass_trials_json(const std::vector<BypassTrial>& trials);

bool wants_bypass_reserve(const std::vector<DecouplingLoopSpec>& loops);

// Connect the two supply pads and the two return pads with direct copper.
BypassReservation reserve_bypass_paths(const Board& board, const RouterOptions& opt, const DecouplingLoopSpec& loop);

struct BypassHooks {
    // Route with the copper held, and give the result for the original board. Return the cause of a failure.
    std::function<std::string(const BypassCopper& held, RouteResult& out)> route;
    // The last trial is now the best result.
    std::function<void()> keep;
};

// Try each requested loop in order. `best` holds the control on entry and changes only if a trial is kept.
// The audit of item 194 measures pour outlines here. tools/bypass_refill.py measures the filled copper.
std::vector<BypassTrial> run_bypass_trials(const Board& board, const RouterOptions& opt,
                                           const std::vector<DecouplingLoopSpec>& loops, RouteResult& best,
                                           const BypassHooks& hooks);

namespace detail {

Board board_with_held(const Board& board, const BypassCopper& held);

// Keep the rules of the caller, route only `nets`, and drop what selects, plans or reports other work.
RouterOptions reserve_options(const RouterOptions& opt, std::vector<std::string> nets);

// Move held copper from the work board into the routed copper of the original board.
// Return the cause if the router removed some of it.
std::string adopt_held(const Board& board, const BypassCopper& held, RouteResult& result);

// Give the cause if a trial changes locked copper, adds a violation, or loses a connection of `best`.
// `violations` and `groups` belong to `best`. `trial_board` can have more planes than `board`.
std::string trial_fault(const Board& board, const Board& trial_board, const RouterOptions& opt,
                        const RouteResult& best, const RouteResult& trial,
                        const std::vector<Violation>& violations, const std::vector<int>& groups);

// Defined in routing_plan.cpp, beside the plan metrics that use the same rules.
std::vector<Violation> new_violations(const std::vector<Violation>& before, const std::vector<Violation>& after);
int count_new_violations(const std::vector<Violation>& before, const std::vector<Violation>& after);
// One group number for each on-board pad of a net to route. -1 for all other pads.
std::vector<int> joined_pad_groups(const Board& board, const RouteResult& result);

}  // namespace detail
}  // namespace kr
