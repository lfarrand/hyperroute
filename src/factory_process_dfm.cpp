// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/factory_process_dfm.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#include "board_shapes.hpp"
#include "kr/copper_density.hpp"

namespace kr {
namespace {

bool valid(Vec2 point) {
    return std::abs(point.x) <= 1e9 && std::abs(point.y) <= 1e9;
}

bool positive(double x) { return x > 0 && x <= 1e9; }
bool nonnegative(double x) { return x == 0 || positive(x); }

bool valid_box(Box box) {
    return valid(Vec2{box.x0, box.y0}) && valid(Vec2{box.x1, box.y1}) &&
           box.x0 < box.x1 && box.y0 < box.y1;
}

// Factory envelopes must be solid. A cutout must not turn a protected area into free space.
bool solid(const Shape& s) {
    if (!s.holes.empty()) return false;
    if (s.kind == Shape::Kind::Circle) return valid(s.a) && positive(s.r);
    if (s.kind == Shape::Kind::Capsule) return valid(s.a) && valid(s.b) && positive(s.r);
    if (s.pts.size() < 3 || !std::all_of(s.pts.begin(), s.pts.end(), valid)) return false;
    double area = 0;
    for (std::size_t i = 1; i < s.pts.size(); ++i)
        area += cross(s.pts[i - 1] - s.pts.front(), s.pts[i] - s.pts.front());
    return area != 0;
}

Shape rectangle(Box box) { return Shape::rect(box.x0, box.y0, box.x1, box.y1); }

FactoryReport unknown(std::string issue) {
    return {FactoryStatus::Unknown, std::move(issue), {}};
}

void flag(FactoryReport& report, std::string rule, const std::string& ref, double measured,
          double limit, bool high = false, std::string other = {}) {
    report.status = FactoryStatus::Fail;
    report.findings.push_back({std::move(rule), ref, std::move(other), measured, limit, high});
}

bool missing_body(const FactoryBody& part) {
    return !solid(part.body) || !part.height_um || !nonnegative(*part.height_um);
}

}  // namespace

FactoryReport FactoryProcessDfmAuditor::selective_wave(const std::optional<WaveTool>& tool,
        Vec2 entry, Vec2 joint, const std::vector<FactoryBody>& neighbours) {
    if (!tool || !positive(tool->outer_diameter_um) || !nonnegative(tool->travel_margin_um) ||
        !nonnegative(tool->standoff_um) || !nonnegative(tool->shadow_um) || !valid(entry) || !valid(joint))
        return unknown("Missing or invalid nozzle envelope or approach.");
    FactoryReport report{FactoryStatus::Pass, {}, {}};
    const double radius = tool->outer_diameter_um / 2 + tool->travel_margin_um;
    for (const auto& part : neighbours) {
        if (!part.bottom) continue;
        if (missing_body(part)) return unknown("Missing underside envelope for " + part.ref);
        if (*part.height_um < tool->standoff_um) continue;
        const double gap = dist_segment_shape(entry, joint, part.body);
        if (gap <= radius)
            flag(report, "nozzle_collision", part.ref, gap, radius, true);
        else if (gap <= radius + tool->shadow_um)
            flag(report, "wave_shadow", part.ref, gap, radius + tool->shadow_um);
    }
    return report;
}

PasteReport FactoryProcessDfmAuditor::pin_in_paste(const std::optional<PasteProfile>& profile,
                                                    const PasteJoint& joint) {
    PasteReport report;
    const double bore_area = std::numbers::pi * joint.finished_bore_um * joint.finished_bore_um / 4e6;
    if (!profile || !positive(profile->stencil_um) || !positive(profile->metal_fraction) ||
        profile->metal_fraction > 1 || !nonnegative(profile->bridge_gap_um) ||
        !positive(joint.finished_bore_um) || !positive(joint.pin_area_mm2) || joint.pin_area_mm2 >= bore_area ||
        !positive(joint.thickness_um) || !nonnegative(joint.fillet_mm3) || !valid_box(joint.aperture) ||
        !std::all_of(joint.adjacent_pads.begin(), joint.adjacent_pads.end(), solid)) {
        report.issue = "Missing or invalid stencil, joint or neighbouring pad geometry.";
        return report;
    }
    report.status = FactoryStatus::Pass;
    const double target = profile->assembly_class == AssemblyClass::Class2 ? 0.75 : 1.0;
    report.barrel_mm3 = (bore_area - joint.pin_area_mm2) * joint.thickness_um / 1000;
    report.required_metal_mm3 = target * report.barrel_mm3 + joint.fillet_mm3;
    const Box a = joint.aperture;
    report.wet_paste_mm3 = (a.x1 - a.x0) * (a.y1 - a.y0) * profile->stencil_um / 1e9;
    report.delivered_metal_mm3 = report.wet_paste_mm3 * profile->metal_fraction;
    report.fill_fraction = std::max(0.0, report.delivered_metal_mm3 - joint.fillet_mm3) / report.barrel_mm3;
    if (report.delivered_metal_mm3 < report.required_metal_mm3)
        flag(report, "barrel_underfill", joint.ref, report.delivered_metal_mm3, report.required_metal_mm3);
    const Shape opening = rectangle(a);
    for (const auto& pad : joint.adjacent_pads) {
        const double gap = dist_shape_shape(opening, pad);
        if (gap == 0 || gap < profile->bridge_gap_um)
            flag(report, "paste_bridge", joint.ref, gap, profile->bridge_gap_um);
    }
    return report;
}

FactoryReport FactoryProcessDfmAuditor::press_fit(const std::optional<PressTool>& tool, Vec2 pin,
                                                  const std::vector<FactoryBody>& neighbours) {
    if (!tool || !positive(tool->anvil_radius_um) || !positive(tool->head_radius_um) ||
        !nonnegative(tool->underside_gap_um) || !nonnegative(tool->head_gap_um) || !valid(pin))
        return unknown("Missing or invalid press tooling envelope.");
    FactoryReport report{FactoryStatus::Pass, {}, {}};
    for (const auto& part : neighbours) {
        if (missing_body(part)) return unknown("Missing press-fit neighbour envelope for " + part.ref);
        const double radius = part.bottom ? tool->anvil_radius_um : tool->head_radius_um;
        const double height = part.bottom ? tool->underside_gap_um : tool->head_gap_um;
        const double gap = dist_point_shape(pin, part.body);
        if (gap <= radius && (part.fragile || *part.height_um >= height))
            flag(report, part.bottom ? "anvil_collision" : "head_collision", part.ref, gap, radius, true);
    }
    return report;
}

FactoryReport FactoryProcessDfmAuditor::coating(const std::optional<CoatingProfile>& profile,
                                                const CoatingSite& site) {
    if (!profile || !nonnegative(profile->keepout_margin_um) || !nonnegative(profile->bleed_um) ||
        !nonnegative(profile->wick_reach_um) || !solid(site.feature) ||
        !std::all_of(site.exclusions.begin(), site.exclusions.end(), valid_box) ||
        !std::all_of(site.wet_regions.begin(), site.wet_regions.end(), valid_box) ||
        !std::all_of(site.shadows.begin(), site.shadows.end(), solid))
        return unknown("Missing or invalid coating profile or geometry.");
    FactoryReport report{FactoryStatus::Pass, {}, {}};
    const Box bounds = site.feature.bbox();
    const auto margin = [&](Box b) {
        return std::min({bounds.x0 - b.x0, b.x1 - bounds.x1, bounds.y0 - b.y0, b.y1 - bounds.y1});
    };
    if (site.must_coat) {
        if (std::none_of(site.wet_regions.begin(), site.wet_regions.end(), [&](Box b) { return margin(b) >= 0; }))
            flag(report, "missing_coat", site.ref, 0, 0);
        for (const auto& shadow : site.shadows)
            if (dist_shape_shape(site.feature, shadow) == 0) flag(report, "coat_shadow", site.ref, 0, 0);
        for (Box b : site.exclusions)
            if (dist_shape_shape(site.feature, rectangle(b)) == 0) flag(report, "coat_excluded", site.ref, 0, 0);
        return report;
    }
    double best = -1e10;
    for (Box b : site.exclusions) best = std::max(best, margin(b));
    if (site.exclusions.empty()) flag(report, "missing_exclusion", site.ref, 0, profile->keepout_margin_um);
    else if (best < profile->keepout_margin_um)
        flag(report, "coat_margin", site.ref, best, profile->keepout_margin_um);
    for (Box b : site.wet_regions) {
        const double gap = dist_shape_shape(site.feature, rectangle(b));
        if (gap <= profile->bleed_um) flag(report, "coat_bleed", site.ref, gap, profile->bleed_um);
    }
    for (const auto& path : site.channels) {
        if (path.size() < 2 || !std::all_of(path.begin(), path.end(), valid))
            return unknown("Incomplete capillary path.");
        double length = 0;
        for (std::size_t i = 1; i < path.size(); ++i) length += norm(path[i] - path[i - 1]);
        if (dist_point_shape(path.back(), site.feature) <= profile->bleed_um && length <= profile->wick_reach_um)
            flag(report, "capillary_wick", site.ref, length, profile->wick_reach_um);
    }
    return report;
}

FactoryReport FactoryProcessDfmAuditor::specialty_fab(const std::optional<FinishProfile>& profile,
        const FinishFeature& feature, const std::optional<Shape>& bevel, const std::optional<Shape>& bar) {
    if (!profile || !solid(feature.artwork) || feature.layer.empty())
        return unknown("Missing fabrication profile, artwork or layer.");
    const bool gold = feature.finish == FabFinish::GoldFinger;
    const auto& layer = gold ? profile->gold_layer :
        feature.finish == FabFinish::PeelableMask ? profile->peelable_layer : profile->carbon_layer;
    if (layer.empty() || (gold && (!bevel || !bar || !solid(*bevel) || !solid(*bar) ||
        !positive(profile->bevel_gap_um) || !positive(profile->plating_bar_gap_um))))
        return unknown("Missing finish layer or bevel and plating bar envelope.");
    FactoryReport report{FactoryStatus::Pass, {}, {}};
    if (feature.layer != layer) flag(report, "finish_layer", feature.ref, 0, 0, false, layer);
    if (gold) {
        const double edge = dist_shape_shape(feature.artwork, *bevel);
        const double plating = dist_shape_shape(feature.artwork, *bar);
        if (edge < profile->bevel_gap_um) flag(report, "finger_bevel", feature.ref, edge, profile->bevel_gap_um);
        if (plating < profile->plating_bar_gap_um)
            flag(report, "plating_bar", feature.ref, plating, profile->plating_bar_gap_um);
    }
    return report;
}

FactoryReport FactoryProcessDfmAuditor::depanel(const std::optional<StrainProfile>& profile,
        const BreakLine& cut, const FactoryBody& part, StrainPart kind, Vec2 long_axis, double length_um) {
    const Vec2 tangent = cut.end - cut.start;
    const bool ceramic = kind == StrainPart::Mlcc;
    if (!profile || !positive(profile->score_gap_um) || !positive(profile->tab_gap_um) ||
        !nonnegative(profile->parallel_tolerance_deg) || profile->parallel_tolerance_deg > 90 ||
        !valid(cut.start) || !valid(cut.end) || norm(tangent) == 0 || !nonnegative(cut.half_width_um) ||
        !solid(part.body) || (ceramic && (!valid(long_axis) || norm(long_axis) == 0 || !positive(length_um))))
        return unknown("Missing strain limits, cut geometry or ceramic orientation.");
    FactoryReport report{FactoryStatus::Pass, {}, {}};
    const double gap = std::max(0.0, dist_segment_shape(cut.start, cut.end, part.body) - cut.half_width_um);
    const double limit = cut.mouse_bite ? profile->tab_gap_um : profile->score_gap_um;
    if (gap < limit) {
        const double sine = std::sin(profile->parallel_tolerance_deg * std::numbers::pi / 180);
        const bool parallel = ceramic && std::abs(cross(tangent, long_axis)) <= norm(tangent) * norm(long_axis) * sine;
        const bool high = !ceramic || (length_um >= 2000 && (cut.mouse_bite || parallel));
        flag(report, cut.mouse_bite ? "tab_strain" : "score_strain", part.ref, gap, limit, high);
    }
    return report;
}

namespace {

struct Obstacle {
    Shape shape;
    Box bounds;
    double gap;
};

std::string collect_obstacles(const KiCadPcb& pcb, const ThievingProfile& p, std::vector<Obstacle>& out) {
    const auto& signals = *p.signals;
    const auto sensitive = [&](const std::string& net) {
        return std::find(signals.nets.begin(), signals.nets.end(), net) != signals.nets.end();
    };
    const auto add = [&](Shape shape, double gap) {
        const Box bounds = shape.bbox().inflated(gap);
        out.push_back({std::move(shape), bounds, gap});
    };
    for (const auto& name : signals.nets)
        if (name.empty() || !pcb.find_net(name)) return "Unresolved protected net: " + name;
    for (const auto& region : signals.regions) {
        if (!solid(region)) return "Invalid RF or impedance keepout.";
        add(region, p.signal_gap_um);
    }
    for (const auto& node : pcb.root.items)
        if ((node.head() == "footprint" || node.head() == "module") && node.find("zone"))
            return "Footprint-local rule areas need board-frame keepouts.";
    const auto track = [&](const KiCadSegment& s) {
        const bool protect = sensitive(s.net_name);
        if (protect || s.layer == p.layer)
            add(Shape::capsule(s.start_um, s.end_um, s.width_um / 2), protect ? p.signal_gap_um : p.clearance_um);
    };
    for (const auto& s : pcb.segments) track(s);
    for (const auto& arc : pcb.arcs)
        for (const auto& chord : arc.chords(true)) track(chord);
    for (const auto& via : pcb.vias) {
        if (!via.padstack_raw.empty()) return "Unsupported via padstack.";
        const double radius = std::max({via.size_um, via.drill_um, via.backdrill_size_um}) / 2;
        add(Shape::circle(via.position_um, radius), sensitive(via.net_name) ? p.signal_gap_um : p.clearance_um);
    }
    const auto geometry = detail::exact_pad_geometry(pcb);
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            const bool protect = sensitive(pad.net_name);
            const double gap = std::max(protect ? p.signal_gap_um : p.clearance_um,
                                        pad.effective_clearance_um(fp).value_or(0));
            if (const auto hole = pad.hole_shape_world()) add(*hole, gap);
            if (pad.pad_type == "np_thru_hole" || (!protect && !pad.on_layer(p.layer))) continue;
            const auto& geom = geometry.at(&pad);
            if (geom.unverified || geom.shapes.empty()) return "Unverified copper on " + fp.reference;
            for (const auto& shape : geom.shapes) add(shape, gap);
        }
    }
    for (const auto& zone : pcb.zones) {
        const bool protect = zone.is_keepout || sensitive(zone.net_name);
        if (!protect && !zone.on_layer(p.layer)) continue;
        if (zone.outline_um.size() < 3) return "Incomplete zone boundary.";
        // Reserve even unfilled pockets. Refilling must not swallow floating copper.
        const double gap = std::max(zone.clearance_um, protect ? p.signal_gap_um : p.clearance_um);
        add(Shape::polygon(zone.outline_um), gap);
        for (const auto& fill : zone.filled_polygons)
            if (protect || fill.layer == p.layer) add(Shape::polygon(fill.pts_um), gap);
    }
    return {};
}

// KiCad coordinates are integer nanometres. Format them without a locale or exponent.
std::string mm(double um) {
    const auto nm = std::llround(std::abs(um) * 1000);
    return (um < 0 ? "-" : "") + std::to_string(nm / 1000000) + "." +
           std::to_string(1000000 + nm % 1000000).substr(1);
}

std::string xy(Vec2 point) { return mm(point.x) + " " + mm(point.y); }

std::string graphic(Vec2 c, const ThievingProfile& p) {
    const double r = p.size_um / 2;
    std::string text;
    if (p.pattern == ThievingPattern::Dot) {
        text = "(gr_circle (center " + xy(c) + ") (end " + xy(c + Vec2{r, 0}) + ")";
    } else if (p.pattern == ThievingPattern::Square) {
        text = "(gr_rect (start " + xy(c - Vec2{r, r}) + ") (end " + xy(c + Vec2{r, r}) + ")";
    } else {
        // One solid X per site. The crossing has no overlapping or touching graphics.
        const double h = r / 2;
        text = "(gr_poly (pts";
        for (Vec2 offset : {Vec2{-r, -h}, {-h, -r}, {0, -h}, {h, -r}, {r, -h}, {h, 0},
                            {r, h}, {h, r}, {0, h}, {-h, r}, {-r, h}, {-h, 0}})
            text += " (xy " + xy(c + offset) + ")";
        text += ")";
    }
    const auto id = deterministic_zone_uuid("thieving " + xy(c), p.layer);
    return text + " (stroke (width 0) (type solid)) (fill yes) (layer \"" + p.layer + "\") (uuid \"" + id + "\"))";
}

bool safe_site(Vec2 c, double radius, double pullback, const std::vector<std::vector<Vec2>>& contours,
               const std::vector<Obstacle>& obstacles) {
    bool inside = false;
    for (const auto& ring : contours) {
        if (dist_point_polyline_closed(c, ring) <= radius + pullback + kArcChordErrorUm) return false;
        if (point_in_polygon(c, ring)) inside = !inside;
    }
    if (!inside) return false;
    for (const auto& obstacle : obstacles)
        if (obstacle.bounds.inflated(radius).contains(c) &&
            dist_point_shape(c, obstacle.shape) <= radius + obstacle.gap) return false;
    return true;
}

ThievingResult refuse(std::string issue) {
    ThievingResult result;
    result.issue = std::move(issue);
    return result;
}

}  // namespace

ThievingResult CopperThievingGenerator::generate(const KiCadPcb& pcb,
                                                 const std::optional<ThievingProfile>& profile) {
    if (!profile || !profile->signals) return refuse("Supply process limits and reviewed signal exclusions.");
    const auto& p = *profile;
    // Whole micrometres keep all four quarter-size vertices on the output lattice.
    if (!positive(p.size_um) || p.size_um != std::floor(p.size_um) || !positive(p.pitch_um) ||
        p.pitch_um != std::floor(p.pitch_um) || !positive(p.clearance_um) ||
        p.pitch_um < p.size_um + p.clearance_um || !positive(p.pullback_um) ||
        !positive(p.signal_gap_um) || p.signal_gap_um < p.clearance_um ||
        !positive(p.target_fraction) || p.target_fraction > 1)
        return refuse("Invalid pattern dimensions, clearances or target fraction.");
    if (!pcb.warnings.empty()) return refuse("Resolve native reader warnings before adding copper.");
    const auto density = audit_copper_density(pcb);
    if (!density.issue.empty()) return refuse(density.issue);
    const auto layer = std::find_if(density.layers.begin(), density.layers.end(),
                                    [&](const auto& l) { return l.name == p.layer; });
    if (layer == density.layers.end()) return refuse("Unknown copper layer.");
    const auto contours = detail::density_contours(pcb);
    std::vector<Obstacle> obstacles;
    const auto issue = collect_obstacles(pcb, p, obstacles);
    if (!issue.empty()) return refuse(issue);

    ThievingResult result;
    result.origin_um = {density.x_um, density.y_um};
    result.columns = density.columns;
    result.rows = density.rows;
    for (std::size_t i = 0; i < layer->cells.size(); ++i) {
        const double fraction = layer->cells[i].fraction;
        result.cells.push_back({density.board_mm2[i], fraction, fraction});
    }
    const double r = p.size_um / 2;
    const bool dot_pattern = p.pattern == ThievingPattern::Dot;
    const double radius = dot_pattern ? r : r * std::numbers::sqrt2;
    // The X removes four edge triangles and four corner triangles, totalling 1.5 times r squared.
    const double area_mm2 = r * r * (dot_pattern ? std::numbers::pi :
                                      p.pattern == ThievingPattern::Square ? 4.0 : 2.5) / 1e6;
    constexpr double cell = CopperDensity::pitch_um;
    const double width = result.columns * cell, height = result.rows * cell;
    if (std::ceil(width / p.pitch_um) * std::ceil(height / p.pitch_um) > 1000000)
        return refuse("Pattern exceeds one million candidate sites.");
    for (double y = p.pitch_um / 2; y < height; y += p.pitch_um) {
        for (double x = p.pitch_um / 2; x < width; x += p.pitch_um) {
            const int row = static_cast<int>(y / cell), col = static_cast<int>(x / cell);
            // Never straddle a cell. This makes the area increment exact for every isolated island.
            if (x - r < col * cell || x + r > (col + 1) * cell ||
                y - r < row * cell || y + r > (row + 1) * cell) continue;
            auto& bin = result.cells[static_cast<std::size_t>(row * result.columns + col)];
            if (bin.board_mm2 <= 0 || bin.after + area_mm2 / bin.board_mm2 > p.target_fraction) continue;
            const Vec2 centre = result.origin_um + Vec2{x, y};
            if (!safe_site(centre, radius, p.pullback_um, contours, obstacles)) continue;
            result.edits.append_raw_elements.push_back(graphic(centre, p));
            result.centres_um.push_back(centre);
            bin.after += area_mm2 / bin.board_mm2;
        }
    }
    return result;
}

}  // namespace kr
