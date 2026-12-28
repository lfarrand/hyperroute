// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hole_spacing_scope.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "kr/placement_io.hpp"
#include "obstacles.hpp"

namespace kr {

bool DruRuleEngine::supports_area_pad_hole(const KiCadPad& pad, const KiCadSExpr* node) {
    if (pad.drill_is_oval && std::abs(pad.drill_size_um.x - pad.drill_size_um.y) > kZeroGap) return false;
    if (node && (node->find("padstack") || node->find("chamfer"))) return false;
    return pad.pad_shape == "circle" || pad.pad_shape == "oval" ||
           pad.pad_shape == "rect" || pad.pad_shape == "roundrect";
}

namespace detail {

double HoleSpacingScope::minimum(const PolicyContext& policy, bool same_net, double floor, double margin,
                                  const DruRuleEngine::AreaPadHole* pad) const {
    if (!policy.dru_active || !policy.dru) return floor;
    const int lo = std::max(0, first);
    const int hi = first < 0 ? policy.nl - 1 : std::min(policy.nl - 1, std::max(first, last));
    // Evaluate each area over the complete drill span before the rule combines or negates the results.
    const auto mask = policy.board_span_to_dru_mask(lo, hi);
    const Vec2 ka = PolicyContext::to_kicad(a.center);
    const Vec2 kb = pad ? pad->drill.a : PolicyContext::to_kicad(b.center);
    for (int layer = lo; layer <= hi; ++layer) {
        const int index = policy.board_to_dru_layer[static_cast<std::size_t>(layer)];
        const auto rule = policy.dru->query_hole_to_hole(index, ka, kb, same_net, a.radius, b.radius, mask, pad);
        floor = std::max(floor, rule.effective_um + margin);
    }
    return floor;
}

bool pad_land_overlaps(const DruRuleEngine::AreaPadHole& pad, const Shape& area) {
    // Contact at the edge alone does not put the pad in the area.
    for (const auto& land : pad.copper) {
        if (land.kind == Shape::Kind::Polygon) {
            if (shapes_strictly_overlap(land, area) && (area.holes.empty() || dist_shape_shape(land, area) == 0))
                return true;
        } else if (shapes_connect(land, area)) {
            return true;
        }
    }
    return false;
}

DruRuleEngine::AreaPadHole make_pad_hole(const KiCadPad& pad, const KiCadSExpr* node, std::string label,
                                        int net, bool use_area, std::vector<std::string>& warnings) {
    DruRuleEngine::AreaPadHole hole{net, std::move(label), pad.hole_shape_world().value(), {}};
    if (!use_area) return hole;
    if (!DruRuleEngine::supports_area_pad_hole(pad, node)) {
        warnings.push_back("hole_to_hole is not applied in full at pad " + hole.label +
                           (pad.drill_is_oval ? ": slot in a rule area" : ": unsupported pad shape in a rule area"));
    } else if (pad.pad_shape == "roundrect" && pad.roundrect_rratio.value_or(0) > 0) {
        const auto center = pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg);
        const double radius = std::min(pad.size_um.x, pad.size_um.y) * std::min(0.5, *pad.roundrect_rratio);
        append_rounded_rect_shapes(center, pad.size_um, radius, pad.rotation_deg, hole.copper);
    } else {
        hole.copper.push_back(pad.copper_shape_world());
    }
    return hole;
}

}  // namespace detail
}  // namespace kr
