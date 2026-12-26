// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/isolation_slots.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "insulation_surface.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

IsolationSlotLimits isolation_slot_limits(double radius_um, const FabCapabilityProfile& fab,
                                          const KiCadDesignRules* rules, bool fills_current) {
    // Use the cutter diameter for an unplated slot.
    const auto& board = rules ? rules->board_rules : KiCadBoardRules{};
    const double copper = std::max({fab.npth_to_copper_um, fab.min_copper_to_routed_edge_um.value_or(0),
                                    board.min_copper_edge_clearance_um.value_or(0),
                                    board.min_hole_clearance_um.value_or(0)});
    const double web = std::max({radius_um, fab.pth_to_hole_um, board.min_hole_to_hole_um.value_or(0)});
    return {2 * radius_um, copper, web, fills_current};
}

namespace detail {
namespace {

using Opening = BoardSurfaceModel::Opening;

double edge_gap(const Shape& slot, const BoardSurfaceModel& model) {
    const auto& poly = model.outer_poly;
    if (!point_in_polygon(slot.a, poly)) return 0;
    double gap = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < poly.size(); ++i)
        gap = std::min(gap, dist_segment_shape(poly[i], poly[(i + 1) % poly.size()], slot));
    // Subtract the maximum chord error of the surface model.
    return model.outer_arcs.empty() ? gap : gap - kArcSampleSagittaUm;
}

std::optional<double> hole_gap(const Shape& slot, const BoardSurfaceModel& model, const KiCadPcb& pcb) {
    double gap = std::numeric_limits<double>::infinity();
    for (const auto& op : model.openings) {
        const double error = op.arcs.empty() ? 0 : kArcSampleSagittaUm;
        gap = std::min(gap, dist_shape_shape(slot, opening_to_shape(op)) - error);
    }
    for (const auto& via : pcb.vias)
        gap = std::min(gap, dist_point_shape(via.position_um, slot) - via.drill_um / 2);
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_type != "thru_hole") continue;
            if (const auto drill = pad.hole_shape_world()) gap = std::min(gap, dist_shape_shape(slot, *drill));
        }
    }
    if (!std::isfinite(gap)) return std::nullopt;
    return gap;
}

double copper_gap(const Shape& slot, const std::vector<CopperGroup>& groups) {
    double gap = std::numeric_limits<double>::infinity();
    for (const auto& group : groups)
        for (const auto& item : group.items)
            gap = std::min(gap, dist_shape_shape(slot, item.shape) - item.grow);
    return gap;
}

}  // namespace

void propose_isolation_slots(InsulationPairResult& row, const IsolationSlotLimits& limits,
                             const KiCadPcb& pcb, const BoardSurfaceModel& model,
                             const std::vector<CopperGroup>& groups, std::size_t a, std::size_t b,
                             std::optional<double> min_slot_um, double indirect_um, double inner_um) {
    const InsulationCheck* clearance = nullptr;
    const InsulationCheck* creepage = nullptr;
    for (const auto& check : row.checks) {
        if (check.finding == InsulationFindingKind::CreepageLow) creepage = &check;
        else if (check.result != InsulationResult::Pass) return;
        if (check.requirement == "clearance") clearance = &check;
    }
    if (!creepage || !clearance) return;

    auto& report = row.isolation_slots.emplace();
    report.limits = limits;
    auto reject = [&](const std::string& reason) { report.rejections.push_back(reason); };
    if (!min_slot_um) return reject("Supply min_slot_width_mm for this pair.");
    if (!limits.fills_current) return reject("Refill the zones in KiCad.");
    if (!(limits.cutter_width_um > 0)) return reject("Supply a positive cutter diameter.");
    if (!row.surface_distance_mm || row.surface_path.size() < 2 || !row.air_distance_mm)
        return reject("The solver cannot measure both distances.");
    const double required = *creepage->required_mm;
    const Vec2 first = row.surface_path.front().pos_um;
    const Vec2 across = row.surface_path.back().pos_um - first;
    const double span = norm(across);
    const double width = std::max(*min_slot_um, limits.cutter_width_um);
    if (!(span > width && span >= width + 2 * limits.copper_gap_um))
        return reject("The gap is too narrow for the slot width and copper clearances.");

    const Vec2 axis = Vec2{-across.y, across.x} * (1 / span);
    const auto& left = groups[a].items;
    const auto& right = groups[b].items;
    auto verify = [&](const Shape& slot) {
        const double copper = copper_gap(slot, groups);
        if (copper <= kZeroGap || copper < limits.copper_gap_um) return reject("Insufficient clearance to copper.");
        const double edge = edge_gap(slot, model);
        if (edge <= kZeroGap || edge < limits.web_um) return reject("Insufficient clearance to the board edge.");
        const auto hole = hole_gap(slot, model, pcb);
        if (hole && (*hole <= kZeroGap || *hole < limits.web_um))
            return reject("Insufficient clearance to a hole or cutout.");

        // Only the surface changes. Check all conductors of both domains again.
        auto trial = model;
        trial.has_openings = true;
        auto& cut = trial.openings.emplace_back();
        cut.kind = Opening::Kind::Capsule;
        cut.a = slot.a;
        cut.b = slot.b;
        cut.r = slot.r;
        cut.min_width_um = cut.max_width_um = width;
        cut.bbox = slot.bbox();
        const auto air = shortest_outer_air_gap(left, right);
        const auto surface = shortest_surface_path(trial, left, right, min_slot_um);
        if (!air.a || air.um / 1000 < *clearance->required_mm)
            return reject("The air distance does not meet the limit.");
        if (!surface.covered || !surface.distance_um)
            return reject("The solver cannot verify the new surface distance.");
        const double after = *surface.distance_um / 1000;
        const double gain = after - *row.surface_distance_mm;
        if (!(gain > 0 && after >= required)) return reject("The slot does not correct the creepage failure.");
        // Item 247 refuses a pass if a path through other copper can be too short.
        if (std::min(indirect_um, inner_um) / 1000 < required)
            return reject("Other copper can give a shorter path.");

        report.proposals.push_back({slot.a, slot.b, width, *row.surface_distance_mm, after, gain, after - required,
                                    air.um / 1000, air.um / 1000 - *clearance->required_mm, copper, edge, hole,
                                    {"mechanical board strength", "flex fatigue", "thermal conductivity reduction",
                                     "other domain pairs", "zone fills after the cut"}});
    };

    // Try the center first. The two other positions divide the gap into thirds.
    for (double fraction : {0.5, 1.0 / 3, 2.0 / 3}) {
        const Vec2 center = first + across * fraction;
        for (double factor : {0.5, 1.0}) {
            const Vec2 offset = axis * (factor * required * 1000);
            verify(Shape::capsule(center - offset, center + offset, width / 2));
        }
    }
}

}  // namespace detail
}  // namespace kr
