// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Copper guidance of a datasheet layout (plan item 388).
//
// The ordinary route is the control. For each matched IC, make the paths, the thermal vias, the pours
// and the keepouts of its template, hold them, and route the board again. Keep the trial only if it
// adds no violation and loses no connection. If the rules of one IC fail together, try each rule alone.
// A dimension that the source does not give comes from the board rules, and the report says so.

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/bypass_reserve.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/layout_template.hpp"
#include "kr/placer.hpp"
#include "kr/power_planes.hpp"
#include "kr/router.hpp"

namespace kr {

enum class LayoutCopperOutcome {
    Kept,
    Rejected,     // a check on the complete trial failed
    NotPossible,  // the board has no legal position, path or layer
    NotGiven,     // the source does not give a necessary dimension
    Measured,     // the rule asks for a distance or a free area; the router got no new copper
};
const char* layout_copper_outcome_name(LayoutCopperOutcome outcome);

struct OmittedVia {
    Vec2 position_mm;  // template coordinates, in the order supplied
    std::string reason;
};

struct LayoutCopperRow {
    std::string ic_ref;
    int rule = 0;  // index in LayoutTemplate::copper
    std::string type;
    std::string node;
    std::string net;
    LayoutCopperOutcome outcome = LayoutCopperOutcome::NotPossible;
    std::string reason;
    std::vector<std::string> chosen;  // values from the board rules, because the source has none
    int paths = 0;
    int vias = 0;  // retained vias
    std::optional<int> requested_vias;
    std::vector<OmittedVia> omitted_vias;
    double length_mm = 0.0;
    std::optional<double> width_mm;
    std::optional<double> measured_mm;
    std::optional<double> limit_mm;
    std::vector<LayoutCitation> citations;
};

struct LayoutCopperReport {
    std::vector<LayoutCopperRow> rows;  // by IC, then in the order of the template
    std::string to_json() const;
};

// One line for each rule.
std::string layout_copper_messages(const LayoutCopperReport& report);

struct LayoutCopperHooks {
    // Route `board` with the copper held, and give the result for `board`. Return the cause of a failure.
    std::function<std::string(const Board& board, const BypassCopper& held, RouteResult& out)> route;
    // The last trial is now the best result.
    std::function<void()> keep;
};

// The zones of the board file as pours. The router of the loop does not use them, but KiCad fills them.
std::vector<Plane> zone_pours(const KiCadPcb& pcb, const Board& board);

// `pours` are the zones that a thermal via can use. `best` holds the control on entry and changes only if a trial is kept. `board` then gets the pours and
// the keepouts of the trial, and `zones` the pours for the board file.
LayoutCopperReport run_layout_copper(Board& board, const RouterOptions& opt, const LayoutPlan& plan,
                                     const PlacerBoard& placed, const std::vector<Plane>& pours, RouteResult& best,
                                     const LayoutCopperHooks& hooks, std::vector<PlannedPlaneZone>& zones);

}  // namespace kr
