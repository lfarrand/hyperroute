// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/legalize_runs.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <thread>
#include <utility>
#include <vector>

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kCoordEps = 1e-6;
constexpr double kLowerBoundSlackUm = 0.002;  // Twice the 1 nm key quantization step.
constexpr double kDedupEpsUm = 1e-9;

double normalize_angle_deg(double deg) {
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (std::abs(a - 360.0) < 1e-9 || std::abs(a) < 1e-9) a = 0.0;
    return a;
}

Vec2 rotate_exact_or_trig(Vec2 p, double deg) {
    const double a = normalize_angle_deg(deg);
    if (std::abs(a - 0.0) < 1e-9) return p;
    if (std::abs(a - 90.0) < 1e-9) return {-p.y, p.x};
    if (std::abs(a - 180.0) < 1e-9) return {-p.x, -p.y};
    if (std::abs(a - 270.0) < 1e-9) return {p.y, -p.x};
    const double rad = a * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c - p.y * s, p.x * s + p.y * c};
}

Vec2 transform_point_at_pose(const PartPoseState& pose, Vec2 local_p) {
    Vec2 p = local_p;
    if (pose.side == PlacerSide::Back) p.x = -p.x;
    p = rotate_exact_or_trig(p, pose.angle_deg);
    return {p.x + pose.pos_um.x, p.y + pose.pos_um.y};
}

Box transform_box_at_pose(const PartPoseState& pose, const Box& local_box) {
    Box out;
    const Vec2 corners[4] = {
        {local_box.x0, local_box.y0},
        {local_box.x1, local_box.y0},
        {local_box.x1, local_box.y1},
        {local_box.x0, local_box.y1},
    };
    for (const Vec2& c : corners) {
        out.add(transform_point_at_pose(pose, c));
    }
    return out;
}

Box courtyard_at_pose(const PlacerPart& part, const PartPoseState& pose) {
    return transform_box_at_pose(pose, part.local_courtyard_um);
}

std::vector<Box> keepouts_at_pose(const PlacerPart& part, const PartPoseState& pose) {
    std::vector<Box> out;
    out.reserve(part.local_keepouts_um.size());
    for (const Box& lko : part.local_keepouts_um) {
        out.push_back(transform_box_at_pose(pose, lko));
    }
    return out;
}

Box collision_bounds_at_pose(const PlacerPart& part, const PartPoseState& pose) {
    Box box = courtyard_at_pose(part, pose);
    for (const Box& lko : part.local_keepouts_um) {
        box.add(transform_box_at_pose(pose, lko));
    }
    for (const PlacerPin& pin : part.pins) {
        const Vec2 wp = transform_point_at_pose(pose, pin.local_pos_um);
        box.add(Box{wp.x - pin.pad_radius_um, wp.y - pin.pad_radius_um,
                    wp.x + pin.pad_radius_um, wp.y + pin.pad_radius_um});
    }
    return box;
}

Box polygon_bbox(const std::vector<Vec2>& poly) {
    Box b;
    for (const Vec2& p : poly) b.add(p);
    return b;
}

std::vector<Vec2> box_to_polygon(const Box& b) {
    return {{b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}};
}

std::vector<Vec2> keepout_polygon(const PlacerKeepout& ko) {
    if (ko.polygon_um.size() >= 3) return ko.polygon_um;
    return box_to_polygon(ko.box_um);
}

bool is_axis_aligned_rect(const std::vector<Vec2>& poly, Box& out_box) {
    if (poly.size() != 4) return false;
    out_box = polygon_bbox(poly);
    if (out_box.x1 - out_box.x0 <= kCoordEps || out_box.y1 - out_box.y0 <= kCoordEps) return false;
    double area2 = 0.0;
    for (std::size_t i = 0; i < 4; ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % 4];
        const bool on_x = std::abs(a.x - out_box.x0) <= kCoordEps || std::abs(a.x - out_box.x1) <= kCoordEps;
        const bool on_y = std::abs(a.y - out_box.y0) <= kCoordEps || std::abs(a.y - out_box.y1) <= kCoordEps;
        if (!on_x || !on_y) return false;
        const bool horiz = std::abs(a.y - b.y) <= kCoordEps;
        const bool vert = std::abs(a.x - b.x) <= kCoordEps;
        if (!horiz && !vert) return false;
        area2 += a.x * b.y - b.x * a.y;
    }
    const double rect_area = (out_box.x1 - out_box.x0) * (out_box.y1 - out_box.y0);
    return std::abs(0.5 * std::abs(area2) - rect_area) <= 1e-3 * rect_area + kCoordEps;
}

bool point_inside_or_on_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    return point_in_polygon(p, poly) || dist_point_polyline_closed(p, poly) <= kCoordEps;
}

bool pad_inside_polygon(Vec2 center, double radius, const std::vector<Vec2>& poly) {
    if (!point_in_polygon(center, poly)) return false;
    return dist_point_polyline_closed(center, poly) >= radius - kCoordEps;
}

bool pad_hits_polygon(Vec2 center, double radius, const std::vector<Vec2>& poly) {
    if (point_in_polygon(center, poly)) return true;
    return dist_point_polyline_closed(center, poly) < radius - kCoordEps;
}

bool box_inside_polygon(const Box& b, const std::vector<Vec2>& poly, double margin) {
    if (poly.size() < 3 || b.empty()) return false;
    const double w = b.x1 - b.x0;
    const double h = b.y1 - b.y0;
    const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
    if (!point_in_polygon(center, poly)) return false;

    const Vec2 corners[4] = {{b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}};
    for (const Vec2& c : corners) {
        if (margin > kCoordEps) {
            if (!point_in_polygon(c, poly)) return false;
            if (dist_point_polyline_closed(c, poly) < margin - kCoordEps) return false;
        } else {
            if (!point_inside_or_on_polygon(c, poly)) return false;
        }
    }

    const double ex = std::min(1e-3, 0.05 * w);
    const double ey = std::min(1e-3, 0.05 * h);
    const Box inner{b.x0 + ex, b.y0 + ey, b.x1 - ex, b.y1 - ey};
    const Vec2 ic[4] = {
        {inner.x0, inner.y0}, {inner.x1, inner.y0}, {inner.x1, inner.y1}, {inner.x0, inner.y1}};
    for (const Vec2& c : ic) {
        if (!point_in_polygon(c, poly)) return false;
    }

    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % n];
        if (p0.x > inner.x0 && p0.x < inner.x1 && p0.y > inner.y0 && p0.y < inner.y1) {
            return false;
        }
        for (int e = 0; e < 4; ++e) {
            if (segments_intersect(ic[e], ic[(e + 1) % 4], p0, p1)) return false;
            if (margin > kCoordEps) {
                if (dist_segment_segment(corners[e], corners[(e + 1) % 4], p0, p1) <
                    margin - kCoordEps) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool box_intersects_polygon(const Box& b, const std::vector<Vec2>& poly) {
    if (poly.size() < 3 || b.empty()) return false;
    const Box pb = polygon_bbox(poly);
    if (b.x1 <= pb.x0 + kCoordEps || b.x0 >= pb.x1 - kCoordEps ||
        b.y1 <= pb.y0 + kCoordEps || b.y0 >= pb.y1 - kCoordEps) {
        return false;
    }

    const double w = b.x1 - b.x0;
    const double h = b.y1 - b.y0;
    const double ex = std::min(1e-3, 0.05 * w);
    const double ey = std::min(1e-3, 0.05 * h);
    const Box inner{b.x0 + ex, b.y0 + ey, b.x1 - ex, b.y1 - ey};
    const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
    if (point_in_polygon(center, poly)) return true;

    const Vec2 ic[4] = {
        {inner.x0, inner.y0}, {inner.x1, inner.y0}, {inner.x1, inner.y1}, {inner.x0, inner.y1}};
    for (const Vec2& c : ic) {
        if (point_in_polygon(c, poly)) return true;
    }

    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % n];
        if (p0.x > inner.x0 && p0.x < inner.x1 && p0.y > inner.y0 && p0.y < inner.y1) {
            return true;
        }
        for (int e = 0; e < 4; ++e) {
            if (segments_intersect(ic[e], ic[(e + 1) % 4], p0, p1)) return true;
        }
    }
    return false;
}

double box_box_distance(const Box& a, const Box& b) {
    const double dx = std::max(0.0, std::max(a.x0 - b.x1, b.x0 - a.x1));
    const double dy = std::max(0.0, std::max(a.y0 - b.y1, b.y0 - a.y1));
    return std::sqrt(dx * dx + dy * dy);
}

bool boxes_strictly_overlap(const Box& a, const Box& b) {
    const double ox = std::min(a.x1, b.x1) - std::max(a.x0, b.x0);
    const double oy = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
    return ox > kCoordEps && oy > kCoordEps;
}

bool boxes_violate_margin(const Box& a, const Box& b, double margin) {
    if (margin < 0.0) return false;
    if (boxes_strictly_overlap(a, b)) return true;
    if (margin > kCoordEps) {
        return box_box_distance(a, b) < margin - kCoordEps;
    }
    return false;
}

bool box_inside_box(const Box& inner, const Box& outer) {
    return inner.x0 >= outer.x0 - kCoordEps && inner.x1 <= outer.x1 + kCoordEps &&
           inner.y0 >= outer.y0 - kCoordEps && inner.y1 <= outer.y1 + kCoordEps;
}

bool box_near_polygon(const Box& b, const std::vector<Vec2>& poly, double rule_um) {
    return rule_um > 0.0 &&
           dist_shape_shape(Shape::polygon(box_to_polygon(b)), Shape::polygon(poly)) <
               rule_um - kCoordEps;
}

bool box_in_region_poly(const Box& b, const std::vector<Vec2>& poly,
                        const std::vector<std::vector<Vec2>>& cutouts) {
    if (!box_inside_polygon(b, poly, 0.0)) return false;
    for (const auto& cut : cutouts) {
        if (cut.size() >= 3 && box_intersects_polygon(b, cut)) return false;
    }
    return true;
}

bool box_hits_region_poly(const Box& b, const std::vector<Vec2>& poly,
                          const std::vector<std::vector<Vec2>>& cutouts) {
    if (!box_intersects_polygon(b, poly)) return false;
    for (const auto& cut : cutouts) {
        if (cut.size() >= 3 && box_inside_polygon(b, cut, 0.0)) return false;
    }
    return true;
}

bool part_has_through_hole(const PlacerPart& part) {
    for (const PlacerPin& pin : part.pins) {
        if (pin.through_hole) return true;
    }
    return false;
}

bool parts_share_side(const PlacerPart& a, PlacerSide side_a, const PlacerPart& b,
                      PlacerSide side_b) {
    if (side_a == side_b) return true;
    return part_has_through_hole(a) || part_has_through_hole(b);
}

bool part_side_matches_pref(PlacerSide side, PlacerSidePreference pref) {
    if (pref == PlacerSidePreference::Any) return true;
    return (pref == PlacerSidePreference::Front) ? (side == PlacerSide::Front)
                                                 : (side == PlacerSide::Back);
}

bool keepout_applies_to_part(const PlacerKeepout& ko, const PlacerPart& part, PlacerSide side) {
    if (ko.kind == PlacerKeepoutKind::Cutout) return true;
    if (ko.side == PlacerSidePreference::Any) return true;
    if (part_has_through_hole(part)) return true;
    return (ko.side == PlacerSidePreference::Front) ? (side == PlacerSide::Front)
                                                    : (side == PlacerSide::Back);
}

bool box_hits_keepout(const Box& b, const PlacerKeepout& ko, const std::vector<Vec2>& poly) {
    return box_intersects_polygon(b, poly) &&
           std::none_of(ko.cutouts_um.begin(), ko.cutouts_um.end(),
                        [&](const auto& ring) { return box_inside_polygon(b, ring, 0.0); });
}

bool pad_hits_keepout(Vec2 center, double radius, const PlacerKeepout& ko,
                      const std::vector<Vec2>& poly) {
    return pad_hits_polygon(center, radius, poly) &&
           std::none_of(ko.cutouts_um.begin(), ko.cutouts_um.end(),
                        [&](const auto& ring) { return pad_inside_polygon(center, radius, ring); });
}

bool part_hits_keepout_at_pose(const PlacerPart& part, const PartPoseState& pose,
                               const Box& courtyard, const PlacerKeepout& ko) {
    if (ko.kind == PlacerKeepoutKind::PanelBody || ko.kind == PlacerKeepoutKind::PanelCopper) {
        PlacerPart copy = part;
        copy.pos_um = pose.pos_um;
        copy.angle_deg = pose.angle_deg;
        copy.side = pose.side;
        if (const auto hit = ko.panel_overlap(copy)) return *hit;
    }
    const auto poly = keepout_polygon(ko);
    if (box_hits_keepout(courtyard, ko, poly)) return true;
    for (const PlacerPin& pin : part.pins) {
        const Vec2 wp = transform_point_at_pose(pose, pin.local_pos_um);
        if (pad_hits_keepout(wp, pin.pad_radius_um, ko, poly)) return true;
    }
    return false;
}

double pair_gap_um_at_sides(const PlacerBoard& board, const PlacerPart& a, PlacerSide side_a,
                            const PlacerPart& b, PlacerSide side_b, const PlacerOptions& options) {
    const bool fixed = a.locked && b.locked;
    const double opt_gap = fixed ? 0.0 : options.courtyard_margin_um;
    if (!board.rules || side_a != side_b) return opt_gap;
    const bool back = side_a == PlacerSide::Back;
    if (fixed) {
        return board.rules->overlap_is_no_error(a.rule_class, b.rule_class, back) ? -1.0 : opt_gap;
    }
    return std::max(opt_gap, board.rules->pair_gap_um(a.rule_class, b.rule_class, back));
}

double edge_rule_um_at_side(const PlacerBoard& board, const PlacerPart& part, PlacerSide side) {
    return board.rules ? board.rules->edge_gap_um(part.rule_class, side == PlacerSide::Back) : 0.0;
}

std::vector<int> effective_allowed_rotations(const PlacerPart& part) {
    std::vector<int> rots;
    if (part.allowed_rotations_deg.empty()) {
        rots = {0, 90, 180, 270};
        return rots;
    }
    for (int r : part.allowed_rotations_deg) {
        int norm_r = r % 360;
        if (norm_r < 0) norm_r += 360;
        if (std::find(rots.begin(), rots.end(), norm_r) == rots.end()) {
            rots.push_back(norm_r);
        }
    }
    std::sort(rots.begin(), rots.end());
    if (rots.empty()) rots.push_back(0);
    return rots;
}

std::vector<PlacerSide> allowed_sides_for_part(const PlacerBoard& board,
                                               const FloorplanSpec& floorplan,
                                               std::size_t part_idx, const PlacerOptions& options) {
    const PlacerPart& part = board.parts[part_idx];
    std::vector<PlacerSide> sides;
    if (options.allow_side_flip && part.allow_side_flip) {
        sides = {PlacerSide::Front, PlacerSide::Back};
    } else {
        sides = {part.side};
    }
    for (const FloorplanBlock& blk : floorplan.blocks) {
        if (!blk.hard_side || blk.preferred_side == PlacerSidePreference::Any) continue;
        if (!floorplan_block_selects(blk, part.ref, part.sheet_name, part.group_names,
                                     part.component_classes)) {
            continue;
        }
        std::erase_if(sides, [&](PlacerSide s) {
            return !part_side_matches_pref(s, blk.preferred_side);
        });
    }
    return sides;
}

PlacerSidePreference preferred_side_for_part(const PlacerPart& part,
                                             const FloorplanSpec& floorplan) {
    for (const FloorplanBlock& blk : floorplan.blocks) {
        if (blk.preferred_side == PlacerSidePreference::Any) continue;
        if (floorplan_block_selects(blk, part.ref, part.sheet_name, part.group_names,
                                     part.component_classes)) {
            return blk.preferred_side;
        }
    }
    return PlacerSidePreference::Any;
}

double side_penalty_um(PlacerSide side, PlacerSide target_side, PlacerSidePreference pref) {
    double pen = 0.0;
    if (pref == PlacerSidePreference::Front && side != PlacerSide::Front) pen = 5000.0;
    if (pref == PlacerSidePreference::Back && side != PlacerSide::Back) pen = 5000.0;
    if (side != target_side && pref == PlacerSidePreference::Any) pen += 50.0;
    return pen;
}

std::int64_t to_nm(double um) {
    return static_cast<std::int64_t>(std::llround(um * 1000.0));
}

LegalizePoseKey make_pose_key(double cost_um, double disp_um, PlacerSide side, double angle_deg,
                              Vec2 pos_um) {
    LegalizePoseKey key;
    key.cost_nm = to_nm(cost_um);
    key.disp_nm = to_nm(disp_um);
    key.side = static_cast<int>(side);
    key.angle_mdeg = static_cast<int>(std::llround(normalize_angle_deg(angle_deg) * 1000.0));
    key.y_nm = to_nm(pos_um.y);
    key.x_nm = to_nm(pos_um.x);
    return key;
}

double round_up_um(double x) { return std::ceil(x - 0.5 * kCoordEps); }
double round_down_um(double x) { return std::floor(x + 0.5 * kCoordEps); }
double snap_to_grid(double v, double grid) {
    if (grid <= kCoordEps) return v;
    return std::round(v / grid) * grid;
}

void sort_unique_coords(std::vector<double>& vals) {
    std::sort(vals.begin(), vals.end());
    std::vector<double> out;
    out.reserve(vals.size());
    for (double v : vals) {
        if (!std::isfinite(v)) continue;
        if (out.empty() || std::abs(v - out.back()) > kDedupEpsUm) {
            out.push_back(v);
        }
    }
    vals = std::move(out);
}

// Compute horizontal scanline edge crossings for `poly` at `y_scan`.
// Returns false if any vertex lies within `2 * kCoveredRunSafetyUm` of `y_scan`,
// so callers conservatively skip pruning on vertex-grazing scanlines.
bool scanline_crossings(const std::vector<Vec2>& poly, double y_scan,
                        std::vector<double>& x_hits) {
    x_hits.clear();
    const std::size_t n = poly.size();
    if (n < 3) return false;
    const double vertex_guard = 2.0 * kCoveredRunSafetyUm;
    for (std::size_t i = 0; i < n; ++i) {
        if (std::abs(poly[i].y - y_scan) <= vertex_guard) return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % n];
        if ((p0.y > y_scan) == (p1.y > y_scan)) continue;
        const double t = (y_scan - p0.y) / (p1.y - p0.y);
        x_hits.push_back(p0.x + t * (p1.x - p0.x));
    }
    if ((x_hits.size() % 2) != 0) return false;
    std::sort(x_hits.begin(), x_hits.end());
    return true;
}

// Compute the feasible X/Y domain box for placing `part` with `local_cw` on `board`.
bool compute_part_domain(const PlacerBoard& board, const FloorplanSpec& floorplan,
                         const PlacerOptions& options, std::size_t part_idx, PlacerSide side,
                         const Box& local_cw, Box& out_domain) {
    if (!board.has_valid_outline()) return false;
    const PlacerPart& part = board.parts[part_idx];
    const double edge_rule = edge_rule_um_at_side(board, part, side);
    const bool contained =
        edge_rule > 0.0 ||
        (!part.allow_body_overhang && (part.pins.empty() || options.require_courtyard_in_outline));
    const double edge_margin = std::max(std::max(0.0, options.outline_margin_um), edge_rule);

    Box domain = board.outline_bbox();
    if (contained) {
        domain = {domain.x0 + edge_margin - local_cw.x0, domain.y0 + edge_margin - local_cw.y0,
                  domain.x1 - edge_margin - local_cw.x1, domain.y1 - edge_margin - local_cw.y1};
    }
    for (const FloorplanBlock& blk : floorplan.blocks) {
        const bool has_poly = blk.hard_fence_polygon_um.size() >= 3;
        if (!has_poly && !blk.hard_fence_um) continue;
        if (!floorplan_block_selects(blk, part.ref, part.sheet_name, part.group_names,
                                     part.component_classes)) {
            continue;
        }
        const Box fb =
            has_poly ? polygon_bbox(blk.hard_fence_polygon_um) : blk.hard_fence_um->to_box();
        domain.x0 = std::max(domain.x0, fb.x0 - local_cw.x0);
        domain.y0 = std::max(domain.y0, fb.y0 - local_cw.y0);
        domain.x1 = std::min(domain.x1, fb.x1 - local_cw.x1);
        domain.y1 = std::min(domain.y1, fb.y1 - local_cw.y1);
    }
    if (domain.x1 < domain.x0 - kCoordEps || domain.y1 < domain.y0 - kCoordEps) return false;
    domain.x1 = std::max(domain.x0, domain.x1);
    domain.y1 = std::max(domain.y0, domain.y1);
    out_domain = domain;
    return true;
}

// Precomputed floorplan membership and net-clearance metadata for fast repeated legality checks.
struct LegalizeContext {
    std::vector<std::vector<std::uint8_t>> block_members;
    std::map<std::string, std::size_t> block_name_to_idx;
    std::map<std::string, double> net_clearance;
    std::map<std::string, double> net_weight;
    double max_keep_away_um = 0.0;
    double max_net_clearance_um = 0.0;
    double max_pair_margin_um = 0.0;

    static LegalizeContext build(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                 const PlacerOptions& options) {
        LegalizeContext ctx;
        const std::size_t n = board.parts.size();
        ctx.block_members.resize(floorplan.blocks.size());
        for (std::size_t bi = 0; bi < floorplan.blocks.size(); ++bi) {
            const FloorplanBlock& blk = floorplan.blocks[bi];
            ctx.block_name_to_idx[blk.name] = bi;
            ctx.block_members[bi].assign(n, std::uint8_t{0});
            for (std::size_t pi = 0; pi < n; ++pi) {
                const PlacerPart& p = board.parts[pi];
                if (floorplan_block_selects(blk, p.ref, p.sheet_name, p.group_names,
                                            p.component_classes)) {
                    ctx.block_members[bi][pi] = std::uint8_t{1};
                }
            }
        }
        for (const FloorplanKeepAway& ka : floorplan.keep_away) {
            if (ka.hard) ctx.max_keep_away_um = std::max(ctx.max_keep_away_um, ka.min_distance_um);
        }
        for (const PlacerNet& net : board.nets) {
            ctx.net_weight[net.name] = net.weight;
            if (net.min_clearance_um > 0.0) {
                ctx.net_clearance[net.name] = net.min_clearance_um;
                ctx.max_net_clearance_um =
                    std::max(ctx.max_net_clearance_um, net.min_clearance_um);
            }
        }
        ctx.max_pair_margin_um =
            std::max({options.courtyard_margin_um,
                      board.rules ? board.rules->widest_gap_um() : 0.0,
                      ctx.max_keep_away_um, ctx.max_net_clearance_um});
        return ctx;
    }
};

// Lightweight read-only net adjacency for exact incident HPWL scoring during legalization.
struct IncidentNetIndex {
    struct PinRef {
        std::size_t part_idx = 0;
        std::size_t pin_idx = 0;
    };
    struct NetRec {
        double weight = 1.0;
        std::vector<PinRef> pins;
    };
    std::vector<NetRec> nets;
    std::vector<std::vector<std::size_t>> part_nets;

    static IncidentNetIndex build(const PlacerBoard& board) {
        IncidentNetIndex idx;
        const std::size_t n = board.parts.size();
        idx.part_nets.resize(n);
        std::map<std::string, double> weights;
        for (const PlacerNet& net : board.nets) {
            weights[net.name] = net.weight;
        }
        std::map<std::string, std::vector<PinRef>> by_net;
        for (std::size_t pi = 0; pi < n; ++pi) {
            const PlacerPart& p = board.parts[pi];
            for (std::size_t ki = 0; ki < p.pins.size(); ++ki) {
                if (!p.pins[ki].net_name.empty()) {
                    by_net[p.pins[ki].net_name].push_back({pi, ki});
                }
            }
        }
        for (auto& [name, pins] : by_net) {
            if (pins.size() < 2) continue;
            const std::size_t ni = idx.nets.size();
            NetRec rec;
            const auto wit = weights.find(name);
            rec.weight = (wit != weights.end()) ? std::max(0.0, wit->second) : 1.0;
            rec.pins = std::move(pins);
            std::vector<std::size_t> seen_parts;
            for (const PinRef& pr : rec.pins) {
                if (std::find(seen_parts.begin(), seen_parts.end(), pr.part_idx) ==
                    seen_parts.end()) {
                    seen_parts.push_back(pr.part_idx);
                    idx.part_nets[pr.part_idx].push_back(ni);
                }
            }
            idx.nets.push_back(std::move(rec));
        }
        return idx;
    }

    double incident_hpwl(const PlacerBoard& board, std::size_t part_idx,
                         const PartPoseState& cand_pose) const {
        double total = 0.0;
        for (std::size_t ni : part_nets[part_idx]) {
            const NetRec& net = nets[ni];
            if (net.pins.size() < 2 || net.weight <= 0.0) continue;
            double min_x = std::numeric_limits<double>::infinity();
            double max_x = -std::numeric_limits<double>::infinity();
            double min_y = std::numeric_limits<double>::infinity();
            double max_y = -std::numeric_limits<double>::infinity();
            for (const PinRef& pr : net.pins) {
                const PlacerPart& p = board.parts[pr.part_idx];
                const PartPoseState pose =
                    (pr.part_idx == part_idx)
                        ? cand_pose
                        : PartPoseState{p.pos_um, p.angle_deg, p.side};
                const Vec2 wp = transform_point_at_pose(pose, p.pins[pr.pin_idx].local_pos_um);
                min_x = std::min(min_x, wp.x);
                max_x = std::max(max_x, wp.x);
                min_y = std::min(min_y, wp.y);
                max_y = std::max(max_y, wp.y);
            }
            total += net.weight * ((max_x - min_x) + (max_y - min_y));
        }
        return total;
    }
};

// Check single-part static constraints (outline, cutouts, board keepouts, hard fences).
bool check_part_static_constraints(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                   const PlacerOptions& options, const LegalizeContext& ctx,
                                   std::size_t part_idx, const PartPoseState& pose,
                                   const Box& cw) {
    const PlacerPart& part = board.parts[part_idx];
    for (const PlacerPin& pin : part.pins) {
        const Vec2 wp = transform_point_at_pose(pose, pin.local_pos_um);
        if (!pad_inside_polygon(wp, pin.pad_radius_um, board.outline_um)) return false;
        for (const auto& cut : board.cutouts_um) {
            if (pad_hits_polygon(wp, pin.pad_radius_um, cut)) return false;
        }
    }

    const double edge_rule = edge_rule_um_at_side(board, part, pose.side);
    const double edge_margin =
        std::max(part.locked ? 0.0 : options.outline_margin_um, edge_rule);
    if (edge_rule > 0.0 ||
        (!part.allow_body_overhang && (part.pins.empty() || options.require_courtyard_in_outline))) {
        if (!box_inside_polygon(cw, board.outline_um, edge_margin)) return false;
    }

    for (const auto& cut : board.cutouts_um) {
        if (box_intersects_polygon(cw, cut) || box_near_polygon(cw, cut, edge_rule)) return false;
    }

    for (const PlacerKeepout& ko : board.keepouts) {
        if (!keepout_applies_to_part(ko, part, pose.side)) continue;
        if (part_hits_keepout_at_pose(part, pose, cw, ko)) return false;
    }

    for (std::size_t bi = 0; bi < floorplan.blocks.size(); ++bi) {
        const FloorplanBlock& blk = floorplan.blocks[bi];
        const bool has_poly = blk.hard_fence_polygon_um.size() >= 3;
        if (!has_poly && !blk.hard_fence_um &&
            !(blk.hard_side && blk.preferred_side != PlacerSidePreference::Any)) {
            continue;
        }
        if (ctx.block_members[bi][part_idx]) {
            if (blk.hard_side && !part_side_matches_pref(pose.side, blk.preferred_side)) {
                return false;
            }
            if (has_poly) {
                if (!box_in_region_poly(cw, blk.hard_fence_polygon_um, blk.hard_fence_cutouts_um)) {
                    return false;
                }
            } else if (blk.hard_fence_um) {
                if (!box_inside_box(cw, blk.hard_fence_um->to_box())) return false;
            }
        } else if (blk.hard_fence_exclusive) {
            if (has_poly) {
                if (box_hits_region_poly(cw, blk.hard_fence_polygon_um,
                                         blk.hard_fence_cutouts_um)) {
                    return false;
                }
            } else if (blk.hard_fence_um) {
                if (boxes_strictly_overlap(cw, blk.hard_fence_um->to_box())) return false;
            }
        }
    }
    return true;
}

// Check pairwise hard constraints between `part_idx` at `pose_a` and `other_idx` at `pose_b`.
bool check_pair_constraints(const PlacerBoard& board, const FloorplanSpec& floorplan,
                            const PlacerOptions& options, const LegalizeContext& ctx,
                            std::size_t part_idx, const PartPoseState& pose_a, const Box& cw_a,
                            const std::vector<Box>& lko_a, std::size_t other_idx,
                            const PartPoseState& pose_b, const Box& cw_b) {
    const PlacerPart& pa = board.parts[part_idx];
    const PlacerPart& pb = board.parts[other_idx];

    if (parts_share_side(pa, pose_a.side, pb, pose_b.side)) {
        const double req_margin =
            pair_gap_um_at_sides(board, pa, pose_a.side, pb, pose_b.side, options);
        if (boxes_violate_margin(cw_a, cw_b, req_margin)) return false;

        for (const Box& lko : keepouts_at_pose(pb, pose_b)) {
            if (boxes_strictly_overlap(cw_a, lko)) return false;
            const auto poly = box_to_polygon(lko);
            for (const PlacerPin& pin : pa.pins) {
                if (pad_hits_polygon(transform_point_at_pose(pose_a, pin.local_pos_um),
                                     pin.pad_radius_um, poly)) {
                    return false;
                }
            }
        }
        for (const Box& lko : lko_a) {
            if (boxes_strictly_overlap(cw_b, lko)) return false;
            const auto poly = box_to_polygon(lko);
            for (const PlacerPin& pin : pb.pins) {
                if (pad_hits_polygon(transform_point_at_pose(pose_b, pin.local_pos_um),
                                     pin.pad_radius_um, poly)) {
                    return false;
                }
            }
        }
    }

    for (const FloorplanKeepAway& ka : floorplan.keep_away) {
        if (!ka.hard) continue;
        const auto it_a = ctx.block_name_to_idx.find(ka.block_a);
        const auto it_b = ctx.block_name_to_idx.find(ka.block_b);
        if (it_a == ctx.block_name_to_idx.end() || it_b == ctx.block_name_to_idx.end()) continue;
        const auto& ma = ctx.block_members[it_a->second];
        const auto& mb = ctx.block_members[it_b->second];
        const bool pair_matches = (ma[part_idx] && mb[other_idx]) || (mb[part_idx] && ma[other_idx]);
        if (pair_matches && box_box_distance(cw_a, cw_b) < ka.min_distance_um - kCoordEps) {
            return false;
        }
    }

    if (!ctx.net_clearance.empty() && parts_share_side(pa, pose_a.side, pb, pose_b.side)) {
        for (const PlacerPin& p1 : pa.pins) {
            if (p1.net_name.empty()) continue;
            const auto it1 = ctx.net_clearance.find(p1.net_name);
            const double c1 = (it1 != ctx.net_clearance.end()) ? it1->second : 0.0;
            const Vec2 w1 = transform_point_at_pose(pose_a, p1.local_pos_um);
            for (const PlacerPin& p2 : pb.pins) {
                if (p2.net_name.empty() || p2.net_name == p1.net_name) continue;
                const auto it2 = ctx.net_clearance.find(p2.net_name);
                const double c2 = (it2 != ctx.net_clearance.end()) ? it2->second : 0.0;
                const double req = std::max(c1, c2);
                if (req <= 0.0) continue;
                const Vec2 w2 = transform_point_at_pose(pose_b, p2.local_pos_um);
                const double gap = norm(w1 - w2) - p1.pad_radius_um - p2.pad_radius_um;
                if (gap < req - kCoordEps) return false;
            }
        }
    }
    return true;
}

// Fast 2D bucket + Y-strip spatial index used during single-board legalization.
class ActiveSpatialIndex {
public:
    ActiveSpatialIndex(const Box& domain, std::size_t part_count)
        : domain_(domain),
          side_(std::max(1, static_cast<int>(std::sqrt(static_cast<double>(
                                std::max<std::size_t>(1, part_count)))))),
          bins_(static_cast<std::size_t>(side_ * side_)),
          y_strips_(static_cast<std::size_t>(side_)),
          courtyards_(part_count),
          collisions_(part_count),
          present_(part_count, std::uint8_t{0}) {
        if (domain_.empty() || domain_.x1 - domain_.x0 <= kCoordEps) {
            domain_.x0 = 0.0;
            domain_.x1 = 1000.0;
        }
        if (domain_.y1 - domain_.y0 <= kCoordEps) {
            domain_.y0 = 0.0;
            domain_.y1 = 1000.0;
        }
    }

    void insert(std::size_t part_idx, const Box& courtyard, const Box& collision) {
        courtyards_[part_idx] = courtyard;
        collisions_[part_idx] = collision;
        present_[part_idx] = 1;
        const int x0 = bin_x(collision.x0);
        const int x1 = bin_x(collision.x1);
        const int y0 = bin_y(collision.y0);
        const int y1 = bin_y(collision.y1);
        if ((x1 - x0 + 1) * (y1 - y0 + 1) <= 64) {
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    bins_[static_cast<std::size_t>(y * side_ + x)].push_back(part_idx);
                }
            }
        } else {
            large_.push_back(part_idx);
        }
        for (int y = y0; y <= y1; ++y) {
            y_strips_[static_cast<std::size_t>(y)].push_back(part_idx);
        }
    }

    void query_box(const Box& q, std::vector<std::size_t>& out) const {
        out.clear();
        const int x0 = bin_x(q.x0);
        const int x1 = bin_x(q.x1);
        const int y0 = bin_y(q.y0);
        const int y1 = bin_y(q.y1);
        if ((x1 - x0 + 1) * (y1 - y0 + 1) <= 64) {
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    const auto& bin = bins_[static_cast<std::size_t>(y * side_ + x)];
                    out.insert(out.end(), bin.begin(), bin.end());
                }
            }
            out.insert(out.end(), large_.begin(), large_.end());
            std::sort(out.begin(), out.end());
            out.erase(std::unique(out.begin(), out.end()), out.end());
        } else {
            for (std::size_t i = 0; i < present_.size(); ++i) {
                if (present_[i]) out.push_back(i);
            }
        }
    }

    void query_y_band(double y_lo, double y_hi, std::vector<std::size_t>& out) const {
        out.clear();
        const int y0 = bin_y(y_lo);
        const int y1 = bin_y(y_hi);
        for (int y = y0; y <= y1; ++y) {
            const auto& strip = y_strips_[static_cast<std::size_t>(y)];
            out.insert(out.end(), strip.begin(), strip.end());
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }

    const Box& courtyard(std::size_t part_idx) const { return courtyards_[part_idx]; }

private:
    int bin_x(double x) const {
        const double t = (x - domain_.x0) / (domain_.x1 - domain_.x0);
        return static_cast<int>(std::clamp(t * side_, 0.0, static_cast<double>(side_ - 1)));
    }
    int bin_y(double y) const {
        const double t = (y - domain_.y0) / (domain_.y1 - domain_.y0);
        return static_cast<int>(std::clamp(t * side_, 0.0, static_cast<double>(side_ - 1)));
    }

    Box domain_;
    int side_ = 1;
    std::vector<std::vector<std::size_t>> bins_;
    std::vector<std::size_t> large_;
    std::vector<std::vector<std::size_t>> y_strips_;
    std::vector<Box> courtyards_;
    std::vector<Box> collisions_;
    std::vector<std::uint8_t> present_;
};

// Build covered runs for one row y using nearby obstacles, outline margins, cutouts,
// keepouts, and exclusive hard fences.
void build_row_covered_runs(const PlacerBoard& board, const FloorplanSpec& floorplan,
                            const PlacerOptions& options, const LegalizeContext& ctx,
                            const ActiveSpatialIndex& spatial, std::size_t part_idx,
                            PlacerSide side, const Box& local_cw, double row_y,
                            const std::vector<std::uint8_t>& active_mask,
                            std::vector<std::size_t>& row_neighbors, CoveredRunSet& out_runs) {
    out_runs.clear();
    const PlacerPart& part = board.parts[part_idx];
    const double edge_rule = edge_rule_um_at_side(board, part, side);
    const bool contained =
        edge_rule > 0.0 ||
        (!part.allow_body_overhang && (part.pins.empty() || options.require_courtyard_in_outline));
    const double edge_margin =
        std::max(part.locked ? 0.0 : options.outline_margin_um, edge_rule);

    // 1. Nearby active parts (courtyard + inter-part gap + local keepouts).
    const double y_lo = row_y + local_cw.y0 - ctx.max_pair_margin_um - kCoordEps;
    const double y_hi = row_y + local_cw.y1 + ctx.max_pair_margin_um + kCoordEps;
    spatial.query_y_band(y_lo, y_hi, row_neighbors);
    for (std::size_t j : row_neighbors) {
        if (j == part_idx || !active_mask[j]) continue;
        const PlacerPart& other = board.parts[j];
        if (!parts_share_side(part, side, other, other.side)) continue;
        const double req_gap =
            pair_gap_um_at_sides(board, part, side, other, other.side, options);
        if (const auto run = blocked_run_for_box(local_cw, row_y, req_gap, spatial.courtyard(j))) {
            out_runs.add_run(run->lo, run->hi);
        }
        if (!other.local_keepouts_um.empty()) {
            const PartPoseState other_pose{other.pos_um, other.angle_deg, other.side};
            for (const Box& lko : keepouts_at_pose(other, other_pose)) {
                if (const auto run = blocked_run_for_box(local_cw, row_y, 0.0, lko)) {
                    out_runs.add_run(run->lo, run->hi);
                }
            }
        }
    }

    // 2. Board outline outside runs and edge margins.
    if (contained) {
        append_blocked_runs_for_outline_outside(local_cw, row_y, edge_margin, board.outline_um,
                                                out_runs);
    }

    // 3. Board cutouts with edge rule.
    for (const auto& cut : board.cutouts_um) {
        append_blocked_runs_for_polygon_obstacle(local_cw, row_y, edge_rule, cut, out_runs);
    }

    // 4. Board keepouts (skip panel keepouts and keepouts with internal window cutouts).
    for (const PlacerKeepout& ko : board.keepouts) {
        if (ko.kind == PlacerKeepoutKind::PanelBody || ko.kind == PlacerKeepoutKind::PanelCopper) {
            continue;
        }
        if (!ko.cutouts_um.empty()) continue;
        if (!keepout_applies_to_part(ko, part, side)) continue;
        append_blocked_runs_for_polygon_obstacle(local_cw, row_y, 0.0, keepout_polygon(ko),
                                                 out_runs);
    }

    // 5. Exclusive rectangular hard fences for non-members.
    for (std::size_t bi = 0; bi < floorplan.blocks.size(); ++bi) {
        const FloorplanBlock& blk = floorplan.blocks[bi];
        if (ctx.block_members[bi][part_idx] || !blk.hard_fence_exclusive) continue;
        if (blk.hard_fence_polygon_um.size() >= 3) {
            if (blk.hard_fence_cutouts_um.empty()) {
                append_blocked_runs_for_polygon_obstacle(local_cw, row_y, 0.0,
                                                         blk.hard_fence_polygon_um, out_runs);
            }
        } else if (blk.hard_fence_um) {
            if (const auto run =
                    blocked_run_for_box(local_cw, row_y, 0.0, blk.hard_fence_um->to_box())) {
                out_runs.add_run(run->lo, run->hi);
            }
        }
    }

    out_runs.finalize();
}

LegalizePose find_best_pose_pruned_impl(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                        const PlacerOptions& options, const LegalizeContext& ctx,
                                        const IncidentNetIndex& net_idx,
                                        const ActiveSpatialIndex& spatial, std::size_t part_idx,
                                        Vec2 target_pos, double target_angle_deg,
                                        PlacerSide target_side,
                                        const std::vector<std::uint8_t>& active_mask,
                                        const LegalizeRunOptions& run_opts,
                                        LegalizeRunStats* stats) {
    LegalizePose best;
    const PlacerPart& part = board.parts[part_idx];
    const auto sides = allowed_sides_for_part(board, floorplan, part_idx, options);
    auto rots = effective_allowed_rotations(part);
    const int pref_rot = static_cast<int>(std::llround(normalize_angle_deg(target_angle_deg)));
    std::stable_sort(rots.begin(), rots.end(), [&](int a, int b) {
        return (a == pref_rot ? 0 : 1) < (b == pref_rot ? 0 : 1);
    });
    const PlacerSidePreference side_pref = preferred_side_for_part(part, floorplan);

    CoveredRunSet row_runs;
    std::vector<std::size_t> row_neighbors;
    std::vector<std::size_t> check_neighbors;

    for (PlacerSide side : sides) {
        const double s_pen = side_penalty_um(side, target_side, side_pref);
        for (int ang : rots) {
            const double angle = static_cast<double>(ang);
            const ContactSiteGrid grid = build_contact_site_grid(
                board, floorplan, options, part_idx, target_pos, angle, side, active_mask,
                run_opts);
            if (!grid.valid || grid.sorted_xs.empty() || grid.outward_ys.empty()) continue;

            const std::size_t nx = grid.sorted_xs.size();
            const std::size_t ny = grid.outward_ys.size();
            if (stats) stats->total_grid_sites += static_cast<std::uint64_t>(nx) * ny;

            const PartPoseState origin_pose{{0.0, 0.0}, angle, side};
            const Box local_cw = courtyard_at_pose(part, origin_pose);
            const Box local_col = collision_bounds_at_pose(part, origin_pose);
            const std::vector<Box> local_lkos = keepouts_at_pose(part, origin_pose);

            const auto mid_it =
                std::lower_bound(grid.sorted_xs.begin(), grid.sorted_xs.end(), target_pos.x);
            const std::size_t mid_idx = static_cast<std::size_t>(mid_it - grid.sorted_xs.begin());

            auto eval_candidate = [&](double x, double y) {
                if (stats) ++stats->legality_checks_run;
                const PartPoseState cand_pose{{x, y}, angle, side};
                const Box cw{local_cw.x0 + x, local_cw.y0 + y, local_cw.x1 + x, local_cw.y1 + y};
                if (!check_part_static_constraints(board, floorplan, options, ctx, part_idx,
                                                   cand_pose, cw)) {
                    return;
                }
                const Box qbox{local_col.x0 + x - ctx.max_pair_margin_um - kCoordEps,
                               local_col.y0 + y - ctx.max_pair_margin_um - kCoordEps,
                               local_col.x1 + x + ctx.max_pair_margin_um + kCoordEps,
                               local_col.y1 + y + ctx.max_pair_margin_um + kCoordEps};
                spatial.query_box(qbox, check_neighbors);
                std::vector<Box> world_lkos;
                if (!local_lkos.empty()) {
                    world_lkos.reserve(local_lkos.size());
                    for (const Box& lko : local_lkos) {
                        world_lkos.push_back({lko.x0 + x, lko.y0 + y, lko.x1 + x, lko.y1 + y});
                    }
                }
                for (std::size_t j : check_neighbors) {
                    if (j == part_idx || !active_mask[j]) continue;
                    const PlacerPart& other = board.parts[j];
                    const PartPoseState other_pose{other.pos_um, other.angle_deg, other.side};
                    if (!check_pair_constraints(board, floorplan, options, ctx, part_idx, cand_pose,
                                                cw, world_lkos, j, other_pose,
                                                spatial.courtyard(j))) {
                        return;
                    }
                }

                const double disp = norm(Vec2{x - target_pos.x, y - target_pos.y});
                const double hpwl =
                    (run_opts.hpwl_weight > 0.0)
                        ? net_idx.incident_hpwl(board, part_idx, cand_pose)
                        : 0.0;
                const double cost = disp + run_opts.hpwl_weight * hpwl + s_pen;
                const LegalizePoseKey key = make_pose_key(cost, disp, side, angle, {x, y});
                if (!best.found || key < best.key) {
                    best.found = true;
                    best.pos_um = {x, y};
                    best.angle_deg = angle;
                    best.side = side;
                    best.cost_um = cost;
                    best.disp_um = disp;
                    best.key = key;
                }
            };

            for (std::size_t r = 0; r < ny; ++r) {
                const double y = grid.outward_ys[r];
                const double dy = std::abs(y - target_pos.y);
                const double row_lb = dy + s_pen;
                if (best.found && row_lb > best.cost_um + kLowerBoundSlackUm) {
                    if (stats) {
                        const std::uint64_t rem_rows = static_cast<std::uint64_t>(ny - r);
                        stats->rows_pruned_by_bound += rem_rows;
                        stats->coordinates_pruned_by_bound += rem_rows * nx;
                    }
                    break;
                }
                if (stats) ++stats->rows_visited;

                build_row_covered_runs(board, floorplan, options, ctx, spatial, part_idx, side,
                                       local_cw, y, active_mask, row_neighbors, row_runs);
                if (stats) stats->covered_runs_built += row_runs.run_count();

                // Right outward scan from mid_idx to nx - 1.
                std::size_t run_cursor_r = 0;
                if (!row_runs.empty() && mid_idx < nx) {
                    const double start_x = grid.sorted_xs[mid_idx];
                    const auto& runs = row_runs.runs();
                    const auto it = std::lower_bound(
                        runs.begin(), runs.end(), start_x,
                        [](const BlockedRun& br, double val) { return br.hi <= val; });
                    run_cursor_r = static_cast<std::size_t>(it - runs.begin());
                }
                std::size_t idx_r = mid_idx;
                while (idx_r < nx) {
                    idx_r = row_runs.skip_covered_ascending(
                        grid.sorted_xs, idx_r, run_cursor_r,
                        stats ? &stats->coordinates_pruned_by_runs : nullptr);
                    if (idx_r >= nx) break;
                    const double x = grid.sorted_xs[idx_r];
                    const double col_lb = norm(Vec2{x - target_pos.x, dy}) + s_pen;
                    if (best.found && col_lb > best.cost_um + kLowerBoundSlackUm) {
                        if (stats) {
                            stats->coordinates_pruned_by_bound +=
                                static_cast<std::uint64_t>(nx - idx_r);
                        }
                        break;
                    }
                    eval_candidate(x, y);
                    ++idx_r;
                }

                // Left outward scan from mid_idx - 1 down to 0.
                std::size_t run_cursor_l = row_runs.run_count();
                if (!row_runs.empty() && mid_idx > 0) {
                    const double start_x = grid.sorted_xs[mid_idx - 1];
                    const auto& runs = row_runs.runs();
                    const auto it = std::upper_bound(
                        runs.begin(), runs.end(), start_x,
                        [](double val, const BlockedRun& br) { return val < br.lo; });
                    run_cursor_l = static_cast<std::size_t>(it - runs.begin());
                }
                std::size_t count_l = mid_idx;
                while (count_l > 0) {
                    count_l = row_runs.skip_covered_descending(
                        grid.sorted_xs, count_l, run_cursor_l,
                        stats ? &stats->coordinates_pruned_by_runs : nullptr);
                    if (count_l == 0) break;
                    const double x = grid.sorted_xs[count_l - 1];
                    const double col_lb = norm(Vec2{x - target_pos.x, dy}) + s_pen;
                    if (best.found && col_lb > best.cost_um + kLowerBoundSlackUm) {
                        if (stats) {
                            stats->coordinates_pruned_by_bound +=
                                static_cast<std::uint64_t>(count_l);
                        }
                        break;
                    }
                    eval_candidate(x, y);
                    --count_l;
                }
            }
        }
    }
    return best;
}

std::vector<std::size_t> ordered_movable_indices(const PlacerBoard& board,
                                                 const FloorplanSpec& floorplan,
                                                 const PlacerOptions& options) {
    const std::vector<std::uint8_t> movable =
        classify_movable_mask(board, options.mode, &floorplan);
    const PlacerIdentityTable ids = resolve_placer_identities(board);
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        if (movable[i]) order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const Box& ca = board.parts[a].local_courtyard_um;
        const Box& cb = board.parts[b].local_courtyard_um;
        const double area_a = std::max(0.0, ca.x1 - ca.x0) * std::max(0.0, ca.y1 - ca.y0);
        const double area_b = std::max(0.0, cb.x1 - cb.x0) * std::max(0.0, cb.y1 - cb.y0);
        if (std::abs(area_a - area_b) > 1e-3) return area_a > area_b;
        return ids.parts[a].key < ids.parts[b].key;
    });
    return order;
}

}  // namespace

// --- CoveredRunSet ---

void CoveredRunSet::clear() { runs_.clear(); }

void CoveredRunSet::reserve(std::size_t count) { runs_.reserve(count); }

void CoveredRunSet::add_run(double lo, double hi) {
    if (!std::isfinite(lo) || !std::isfinite(hi)) return;
    if (!(lo < hi)) return;
    runs_.push_back({lo, hi});
}

void CoveredRunSet::finalize() {
    if (runs_.size() <= 1) return;
    std::sort(runs_.begin(), runs_.end(), [](const BlockedRun& a, const BlockedRun& b) {
        return a.lo != b.lo ? a.lo < b.lo : a.hi < b.hi;
    });
    std::size_t write = 0;
    for (std::size_t i = 1; i < runs_.size(); ++i) {
        // Merge overlapping open intervals (keep touching open intervals separate so a
        // shared endpoint x == runs_[write].hi == runs_[i].lo stays uncovered).
        if (runs_[i].lo < runs_[write].hi) {
            if (runs_[i].hi > runs_[write].hi) runs_[write].hi = runs_[i].hi;
        } else {
            runs_[++write] = runs_[i];
        }
    }
    runs_.resize(write + 1);
}

const BlockedRun* CoveredRunSet::covering_run(double x) const {
    if (runs_.empty()) return nullptr;
    const auto it = std::lower_bound(
        runs_.begin(), runs_.end(), x, [](const BlockedRun& br, double val) { return br.hi <= val; });
    if (it != runs_.end() && it->lo < x && x < it->hi) {
        return &(*it);
    }
    return nullptr;
}

bool CoveredRunSet::contains(double x) const { return covering_run(x) != nullptr; }

double CoveredRunSet::next_uncovered_right(double x) const {
    const BlockedRun* run = covering_run(x);
    return run ? run->hi : x;
}

double CoveredRunSet::next_uncovered_left(double x) const {
    const BlockedRun* run = covering_run(x);
    return run ? run->lo : x;
}

std::size_t CoveredRunSet::skip_covered_ascending(const std::vector<double>& sorted_xs,
                                                  std::size_t idx, std::size_t& run_cursor,
                                                  std::uint64_t* pruned_count) const {
    const std::size_t n = sorted_xs.size();
    const std::size_t rcount = runs_.size();
    while (idx < n) {
        const double x = sorted_xs[idx];
        while (run_cursor < rcount && runs_[run_cursor].hi <= x) {
            ++run_cursor;
        }
        if (run_cursor >= rcount || x <= runs_[run_cursor].lo) {
            return idx;
        }
        const double hi = runs_[run_cursor].hi;
        const auto next_it = std::lower_bound(
            sorted_xs.begin() + static_cast<std::ptrdiff_t>(idx), sorted_xs.end(), hi);
        const std::size_t next_idx = static_cast<std::size_t>(next_it - sorted_xs.begin());
        if (pruned_count) {
            *pruned_count += static_cast<std::uint64_t>(next_idx - idx);
        }
        idx = next_idx;
        ++run_cursor;
    }
    return idx;
}

std::size_t CoveredRunSet::skip_covered_descending(const std::vector<double>& sorted_xs,
                                                   std::size_t count_left, std::size_t& run_cursor,
                                                   std::uint64_t* pruned_count) const {
    if (run_cursor > runs_.size()) run_cursor = runs_.size();
    while (count_left > 0) {
        const double x = sorted_xs[count_left - 1];
        while (run_cursor > 0 && runs_[run_cursor - 1].lo >= x) {
            --run_cursor;
        }
        if (run_cursor == 0 || x >= runs_[run_cursor - 1].hi) {
            return count_left;
        }
        const double lo = runs_[run_cursor - 1].lo;
        const auto next_it = std::upper_bound(
            sorted_xs.begin(), sorted_xs.begin() + static_cast<std::ptrdiff_t>(count_left), lo);
        const std::size_t next_left = static_cast<std::size_t>(next_it - sorted_xs.begin());
        if (pruned_count) {
            *pruned_count += static_cast<std::uint64_t>(count_left - next_left);
        }
        count_left = next_left;
        --run_cursor;
    }
    return count_left;
}

std::int64_t CoveredRunSet::skip_grid_right(double origin_x, double step_x, std::int64_t ix,
                                            std::int64_t ix_max, std::size_t& run_cursor,
                                            std::uint64_t* pruned_count) const {
    if (!(step_x > 0.0)) return ix;
    const std::size_t rcount = runs_.size();
    while (ix <= ix_max) {
        const double x = origin_x + static_cast<double>(ix) * step_x;
        while (run_cursor < rcount && runs_[run_cursor].hi <= x) {
            ++run_cursor;
        }
        if (run_cursor >= rcount || x <= runs_[run_cursor].lo) {
            return ix;
        }
        const double hi = runs_[run_cursor].hi;
        const double raw = std::ceil((hi - origin_x) / step_x);
        std::int64_t next_ix =
            (raw >= static_cast<double>(ix_max + 1)) ? (ix_max + 1) : static_cast<std::int64_t>(raw);
        while (next_ix <= ix_max && origin_x + static_cast<double>(next_ix) * step_x < hi) {
            ++next_ix;
        }
        while (next_ix > ix && origin_x + static_cast<double>(next_ix - 1) * step_x >= hi) {
            --next_ix;
        }
        if (next_ix <= ix) return ix;
        if (pruned_count) {
            *pruned_count += static_cast<std::uint64_t>(next_ix - ix);
        }
        ix = next_ix;
        ++run_cursor;
    }
    return ix;
}

std::int64_t CoveredRunSet::skip_grid_left(double origin_x, double step_x, std::int64_t ix,
                                           std::int64_t ix_min, std::size_t& run_cursor,
                                           std::uint64_t* pruned_count) const {
    if (!(step_x > 0.0)) return ix;
    if (run_cursor > runs_.size()) run_cursor = runs_.size();
    while (ix >= ix_min) {
        const double x = origin_x + static_cast<double>(ix) * step_x;
        while (run_cursor > 0 && runs_[run_cursor - 1].lo >= x) {
            --run_cursor;
        }
        if (run_cursor == 0 || x >= runs_[run_cursor - 1].hi) {
            return ix;
        }
        const double lo = runs_[run_cursor - 1].lo;
        const double raw = std::floor((lo - origin_x) / step_x);
        std::int64_t next_ix =
            (raw <= static_cast<double>(ix_min - 1)) ? (ix_min - 1) : static_cast<std::int64_t>(raw);
        while (next_ix >= ix_min && origin_x + static_cast<double>(next_ix) * step_x > lo) {
            --next_ix;
        }
        while (next_ix < ix && origin_x + static_cast<double>(next_ix + 1) * step_x <= lo) {
            ++next_ix;
        }
        if (next_ix >= ix) return ix;
        if (pruned_count) {
            *pruned_count += static_cast<std::uint64_t>(ix - next_ix);
        }
        ix = next_ix;
        --run_cursor;
    }
    return ix;
}

// --- Exact obstacle-to-run projections ---

std::optional<BlockedRun> blocked_run_for_box(const Box& local_courtyard, double row_y,
                                              double required_gap_um, const Box& obstacle_box) {
    if (required_gap_um < 0.0 || local_courtyard.empty() || obstacle_box.empty()) {
        return std::nullopt;
    }
    const double oy = std::min(row_y + local_courtyard.y1, obstacle_box.y1) -
                      std::max(row_y + local_courtyard.y0, obstacle_box.y0);
    if (oy > kCoordEps) {
        if (required_gap_um <= kCoordEps) {
            if (local_courtyard.x1 - local_courtyard.x0 <= kCoordEps ||
                obstacle_box.x1 - obstacle_box.x0 <= kCoordEps) {
                return std::nullopt;
            }
            const double lo = obstacle_box.x0 - local_courtyard.x1 + kCoveredRunSafetyUm;
            const double hi = obstacle_box.x1 - local_courtyard.x0 - kCoveredRunSafetyUm;
            if (lo < hi) return BlockedRun{lo, hi};
            return std::nullopt;
        }
        const double lo =
            obstacle_box.x0 - local_courtyard.x1 - required_gap_um + kCoveredRunSafetyUm;
        const double hi =
            obstacle_box.x1 - local_courtyard.x0 + required_gap_um - kCoveredRunSafetyUm;
        if (lo < hi) return BlockedRun{lo, hi};
        return std::nullopt;
    }

    if (required_gap_um <= kCoordEps) return std::nullopt;
    const double dy = std::max(
        0.0, std::max(obstacle_box.y0 - (row_y + local_courtyard.y1),
                      (row_y + local_courtyard.y0) - obstacle_box.y1));
    const double eff_gap = required_gap_um - kCoordEps;
    if (dy >= eff_gap - kCoveredRunSafetyUm) return std::nullopt;
    const double max_dx = std::sqrt(std::max(0.0, eff_gap * eff_gap - dy * dy)) - kCoveredRunSafetyUm;
    if (!(max_dx > 0.0)) return std::nullopt;
    const double lo = obstacle_box.x0 - local_courtyard.x1 - max_dx;
    const double hi = obstacle_box.x1 - local_courtyard.x0 + max_dx;
    if (lo < hi) return BlockedRun{lo, hi};
    return std::nullopt;
}

void append_blocked_runs_for_polygon_obstacle(const Box& local_courtyard, double row_y,
                                              double required_gap_um,
                                              const std::vector<Vec2>& polygon,
                                              CoveredRunSet& out) {
    if (polygon.size() < 3 || local_courtyard.empty()) return;
    const Box pb = polygon_bbox(polygon);
    const double pad = std::max(0.0, required_gap_um);
    if (row_y + local_courtyard.y1 < pb.y0 - pad - kCoordEps ||
        row_y + local_courtyard.y0 > pb.y1 + pad + kCoordEps) {
        return;
    }

    Box rect_box;
    if (is_axis_aligned_rect(polygon, rect_box)) {
        if (pad > kCoordEps) {
            if (const auto run = blocked_run_for_box(local_courtyard, row_y, pad, rect_box)) {
                out.add_run(run->lo, run->hi);
            }
            return;
        }
        const double w = local_courtyard.x1 - local_courtyard.x0;
        const double h = local_courtyard.y1 - local_courtyard.y0;
        const double ex = std::min(1e-3, 0.05 * w);
        const double ey = std::min(1e-3, 0.05 * h);
        const Box inner_cw{local_courtyard.x0 + ex, local_courtyard.y0 + ey,
                           local_courtyard.x1 - ex, local_courtyard.y1 - ey};
        if (const auto run = blocked_run_for_box(inner_cw, row_y, 0.0, rect_box)) {
            out.add_run(run->lo, run->hi);
        }
        return;
    }

    // General polygon: scanline interior intervals for courtyard center and shrunk inner corners.
    const double w = local_courtyard.x1 - local_courtyard.x0;
    const double h = local_courtyard.y1 - local_courtyard.y0;
    const double ex = std::min(1e-3, 0.05 * w);
    const double ey = std::min(1e-3, 0.05 * h);
    const double mx = 0.5 * (local_courtyard.x0 + local_courtyard.x1);
    const double my = 0.5 * (local_courtyard.y0 + local_courtyard.y1);
    const std::array<Vec2, 5> probes = {{
        {mx, my},
        {local_courtyard.x0 + ex, local_courtyard.y0 + ey},
        {local_courtyard.x1 - ex, local_courtyard.y0 + ey},
        {local_courtyard.x1 - ex, local_courtyard.y1 - ey},
        {local_courtyard.x0 + ex, local_courtyard.y1 - ey},
    }};

    std::vector<double> hits;
    for (const Vec2& pr : probes) {
        if (!scanline_crossings(polygon, row_y + pr.y, hits)) continue;
        for (std::size_t k = 0; k + 1 < hits.size(); k += 2) {
            const double lo = hits[k] - pr.x + kCoveredRunSafetyUm;
            const double hi = hits[k + 1] - pr.x - kCoveredRunSafetyUm;
            out.add_run(lo, hi);
        }
    }

    // If an edge rule applies, any crossing within `pad - kCoveredRunSafetyUm` of an outer
    // corner is strictly closer than `pad` to that polygon edge.
    if (pad > kCoveredRunSafetyUm + kCoordEps) {
        const double shrink_pad = pad - kCoveredRunSafetyUm;
        const std::array<Vec2, 4> corners = {{
            {local_courtyard.x0, local_courtyard.y0},
            {local_courtyard.x1, local_courtyard.y0},
            {local_courtyard.x1, local_courtyard.y1},
            {local_courtyard.x0, local_courtyard.y1},
        }};
        for (const Vec2& c : corners) {
            if (!scanline_crossings(polygon, row_y + c.y, hits)) continue;
            for (double hx : hits) {
                out.add_run(hx - c.x - shrink_pad, hx - c.x + shrink_pad);
            }
        }
    }
}

void append_blocked_runs_for_outline_outside(const Box& local_courtyard, double row_y,
                                             double edge_margin_um,
                                             const std::vector<Vec2>& outline,
                                             CoveredRunSet& out) {
    if (outline.size() < 3 || local_courtyard.empty()) return;
    const double margin = std::max(0.0, edge_margin_um);
    const Box ob = polygon_bbox(outline);
    const double big_lo = ob.x0 - (local_courtyard.x1 - local_courtyard.x0) - 1e6;
    const double big_hi = ob.x1 + (local_courtyard.x1 - local_courtyard.x0) + 1e6;

    // Whole row outside outline Y bounds -> block full span.
    if (row_y + local_courtyard.y0 < ob.y0 + margin - kCoveredRunSafetyUm ||
        row_y + local_courtyard.y1 > ob.y1 - margin + kCoveredRunSafetyUm) {
        out.add_run(big_lo, big_hi);
        return;
    }

    // Bounding-box X margin limits.
    const double min_legal_x = ob.x0 + margin - local_courtyard.x0 - kCoveredRunSafetyUm;
    const double max_legal_x = ob.x1 - margin - local_courtyard.x1 + kCoveredRunSafetyUm;
    out.add_run(big_lo, min_legal_x);
    out.add_run(max_legal_x, big_hi);

    Box rect_box;
    if (is_axis_aligned_rect(outline, rect_box)) {
        return;
    }

    // Non-rectangular outline: block outside intervals for center and all four corners.
    const double mx = 0.5 * (local_courtyard.x0 + local_courtyard.x1);
    const double my = 0.5 * (local_courtyard.y0 + local_courtyard.y1);
    const std::array<Vec2, 5> probes = {{
        {mx, my},
        {local_courtyard.x0, local_courtyard.y0},
        {local_courtyard.x1, local_courtyard.y0},
        {local_courtyard.x1, local_courtyard.y1},
        {local_courtyard.x0, local_courtyard.y1},
    }};
    const double edge_expand =
        (margin > kCoveredRunSafetyUm + kCoordEps) ? (margin - kCoveredRunSafetyUm) : 0.0;

    std::vector<double> hits;
    for (std::size_t pi = 0; pi < probes.size(); ++pi) {
        const Vec2& pr = probes[pi];
        if (!scanline_crossings(outline, row_y + pr.y, hits)) continue;
        if (hits.empty()) {
            out.add_run(big_lo, big_hi);
            return;
        }
        const double inset = (pi > 0 && edge_expand > 0.0) ? edge_expand : -kCoveredRunSafetyUm;
        // Left exterior (-inf, hits[0] + inset).
        out.add_run(big_lo, hits.front() - pr.x + inset);
        // Interior gaps between disjoint polygon spans (hits[2k+1] - inset, hits[2k+2] + inset).
        for (std::size_t k = 1; k + 1 < hits.size(); k += 2) {
            out.add_run(hits[k] - pr.x - inset, hits[k + 1] - pr.x + inset);
        }
        // Right exterior (hits.back() - inset, +inf).
        out.add_run(hits.back() - pr.x - inset, big_hi);
    }
}

// --- Outward contact-site generator ---

ContactSiteGrid build_contact_site_grid(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                        const PlacerOptions& options, std::size_t part_idx,
                                        Vec2 target_pos, double angle_deg, PlacerSide side,
                                        const std::vector<std::uint8_t>& active_mask,
                                        const LegalizeRunOptions& run_opts) {
    ContactSiteGrid grid_out;
    if (part_idx >= board.parts.size() || !board.has_valid_outline()) return grid_out;

    const PlacerPart& part = board.parts[part_idx];
    const PartPoseState origin_pose{{0.0, 0.0}, angle_deg, side};
    const Box local_cw = courtyard_at_pose(part, origin_pose);
    Box domain;
    if (!compute_part_domain(board, floorplan, options, part_idx, side, local_cw, domain)) {
        return grid_out;
    }
    grid_out.domain_um = domain;
    grid_out.valid = true;

    const double grid_um = options.placement_grid_um > kCoordEps ? options.placement_grid_um : 1.0;
    const int max_steps = std::max(1, run_opts.max_grid_steps_per_axis);
    const double edge_rule = edge_rule_um_at_side(board, part, side);
    const double edge_margin =
        std::max(part.locked ? 0.0 : options.outline_margin_um, edge_rule);

    auto add_x = [&](double x) {
        if (x >= domain.x0 - kCoordEps && x <= domain.x1 + kCoordEps) {
            grid_out.sorted_xs.push_back(std::clamp(x, domain.x0, domain.x1));
        }
    };
    auto add_y = [&](double y) {
        if (y >= domain.y0 - kCoordEps && y <= domain.y1 + kCoordEps) {
            grid_out.sorted_ys.push_back(std::clamp(y, domain.y0, domain.y1));
        }
    };

    // Always include clamped target, grid-snapped target, and domain edges.
    add_x(std::clamp(target_pos.x, domain.x0, domain.x1));
    add_x(snap_to_grid(std::clamp(target_pos.x, domain.x0, domain.x1), grid_um));
    add_x(domain.x0);
    add_x(domain.x1);
    add_y(std::clamp(target_pos.y, domain.y0, domain.y1));
    add_y(snap_to_grid(std::clamp(target_pos.y, domain.y0, domain.y1), grid_um));
    add_y(domain.y0);
    add_y(domain.y1);

    if (run_opts.include_grid_lines) {
        const double span_x = domain.x1 - domain.x0;
        const double span_y = domain.y1 - domain.y0;
        const double step_x =
            std::max(grid_um, std::ceil((span_x / static_cast<double>(max_steps)) / grid_um) * grid_um);
        const double step_y =
            std::max(grid_um, std::ceil((span_y / static_cast<double>(max_steps)) / grid_um) * grid_um);
        const double start_x = std::ceil((domain.x0 - kCoordEps) / step_x) * step_x;
        for (double x = start_x; x <= domain.x1 + kCoordEps && x + step_x > x; x += step_x) {
            add_x(x);
        }
        const double start_y = std::ceil((domain.y0 - kCoordEps) / step_y) * step_y;
        for (double y = start_y; y <= domain.y1 + kCoordEps && y + step_y > y; y += step_y) {
            add_y(y);
        }
    }

    if (run_opts.include_neighbor_contact_edges) {
        auto add_box_contacts = [&](const Box& b, double gap) {
            if (gap < 0.0 || b.empty()) return;
            add_x(round_up_um(b.x1 + gap - local_cw.x0));
            add_x(round_down_um(b.x0 - gap - local_cw.x1));
            add_y(round_up_um(b.y1 + gap - local_cw.y0));
            add_y(round_down_um(b.y0 - gap - local_cw.y1));
        };

        const double radius = run_opts.contact_search_radius_um;
        for (std::size_t j = 0; j < board.parts.size(); ++j) {
            if (j == part_idx || j >= active_mask.size() || !active_mask[j]) continue;
            const PlacerPart& other = board.parts[j];
            if (!parts_share_side(part, side, other, other.side)) continue;
            const PartPoseState other_pose{other.pos_um, other.angle_deg, other.side};
            const Box ocw = courtyard_at_pose(other, other_pose);
            if (radius > 0.0) {
                const Vec2 oc{0.5 * (ocw.x0 + ocw.x1), 0.5 * (ocw.y0 + ocw.y1)};
                if (norm(oc - target_pos) > radius) continue;
            }
            const double gap = pair_gap_um_at_sides(board, part, side, other, other.side, options);
            add_box_contacts(ocw, gap);
            for (const Box& lko : keepouts_at_pose(other, other_pose)) {
                add_box_contacts(lko, 0.0);
            }
        }
        for (const auto& cut : board.cutouts_um) {
            if (cut.size() >= 3) add_box_contacts(polygon_bbox(cut), edge_rule);
        }
        for (const PlacerKeepout& ko : board.keepouts) {
            if (!keepout_applies_to_part(ko, part, side)) continue;
            add_box_contacts(polygon_bbox(keepout_polygon(ko)), 0.0);
        }
        for (const FloorplanBlock& blk : floorplan.blocks) {
            if (!blk.hard_fence_exclusive) continue;
            if (floorplan_block_selects(blk, part.ref, part.sheet_name, part.group_names,
                                        part.component_classes)) {
                continue;
            }
            if (blk.hard_fence_polygon_um.size() >= 3) {
                add_box_contacts(polygon_bbox(blk.hard_fence_polygon_um), 0.0);
            } else if (blk.hard_fence_um) {
                add_box_contacts(blk.hard_fence_um->to_box(), 0.0);
            }
        }
        for (const Vec2& v : board.outline_um) {
            add_x(round_up_um(v.x + edge_margin - local_cw.x0));
            add_x(round_down_um(v.x - edge_margin - local_cw.x1));
            add_y(round_up_um(v.y + edge_margin - local_cw.y0));
            add_y(round_down_um(v.y - edge_margin - local_cw.y1));
        }
    }

    sort_unique_coords(grid_out.sorted_xs);
    sort_unique_coords(grid_out.sorted_ys);
    grid_out.outward_ys = grid_out.sorted_ys;
    std::sort(grid_out.outward_ys.begin(), grid_out.outward_ys.end(), [&](double a, double b) {
        const double da = std::abs(a - target_pos.y);
        const double db = std::abs(b - target_pos.y);
        if (da != db) return da < db;
        return a < b;
    });
    return grid_out;
}

std::vector<ContactSite> generate_outward_contact_sites(const ContactSiteGrid& grid,
                                                        Vec2 target_pos, std::size_t max_sites) {
    std::vector<ContactSite> sites;
    if (!grid.valid || grid.sorted_xs.empty() || grid.sorted_ys.empty()) return sites;
    sites.reserve(grid.sorted_xs.size() * grid.sorted_ys.size());
    for (double y : grid.sorted_ys) {
        const double dy = y - target_pos.y;
        const std::int64_t y_nm = to_nm(y);
        for (double x : grid.sorted_xs) {
            const double disp = norm(Vec2{x - target_pos.x, dy});
            sites.push_back({{x, y}, to_nm(disp), y_nm, to_nm(x)});
        }
    }
    if (max_sites > 0 && max_sites < sites.size()) {
        std::nth_element(sites.begin(),
                         sites.begin() + static_cast<std::ptrdiff_t>(max_sites), sites.end());
        sites.resize(max_sites);
    }
    std::sort(sites.begin(), sites.end());
    return sites;
}

// --- Exact legality check and single-part legalizers ---

bool is_legalize_pose_valid(const PlacerBoard& board, const FloorplanSpec& floorplan,
                            const PlacerOptions& options, std::size_t part_idx, Vec2 pos_um,
                            double angle_deg, PlacerSide side,
                            const std::vector<std::uint8_t>& active_mask) {
    if (part_idx >= board.parts.size() || !board.has_valid_outline()) return false;
    const LegalizeContext ctx = LegalizeContext::build(board, floorplan, options);
    const PlacerPart& part = board.parts[part_idx];
    const PartPoseState pose{pos_um, angle_deg, side};
    const Box cw = courtyard_at_pose(part, pose);
    if (!check_part_static_constraints(board, floorplan, options, ctx, part_idx, pose, cw)) {
        return false;
    }
    const std::vector<Box> lko_a = keepouts_at_pose(part, pose);
    for (std::size_t j = 0; j < board.parts.size(); ++j) {
        if (j == part_idx || j >= active_mask.size() || !active_mask[j]) continue;
        const PlacerPart& other = board.parts[j];
        const PartPoseState other_pose{other.pos_um, other.angle_deg, other.side};
        const Box cw_b = courtyard_at_pose(other, other_pose);
        if (!check_pair_constraints(board, floorplan, options, ctx, part_idx, pose, cw, lko_a, j,
                                    other_pose, cw_b)) {
            return false;
        }
    }
    return true;
}

LegalizePose find_best_legal_pose_reference(const PlacerBoard& board,
                                            const FloorplanSpec& floorplan,
                                            const PlacerOptions& options, std::size_t part_idx,
                                            Vec2 target_pos, double target_angle_deg,
                                            PlacerSide target_side,
                                            const std::vector<std::uint8_t>& active_mask,
                                            const LegalizeRunOptions& run_opts,
                                            LegalizeRunStats* stats) {
    LegalizePose best;
    if (part_idx >= board.parts.size() || !board.has_valid_outline()) return best;

    const LegalizeContext ctx = LegalizeContext::build(board, floorplan, options);
    const IncidentNetIndex net_idx = IncidentNetIndex::build(board);
    const PlacerPart& part = board.parts[part_idx];
    const auto sides = allowed_sides_for_part(board, floorplan, part_idx, options);
    auto rots = effective_allowed_rotations(part);
    const int pref_rot = static_cast<int>(std::llround(normalize_angle_deg(target_angle_deg)));
    std::stable_sort(rots.begin(), rots.end(), [&](int a, int b) {
        return (a == pref_rot ? 0 : 1) < (b == pref_rot ? 0 : 1);
    });
    const PlacerSidePreference side_pref = preferred_side_for_part(part, floorplan);

    std::vector<Box> active_cws(board.parts.size());
    for (std::size_t j = 0; j < board.parts.size(); ++j) {
        if (j < active_mask.size() && active_mask[j]) {
            const PlacerPart& o = board.parts[j];
            active_cws[j] = courtyard_at_pose(o, {o.pos_um, o.angle_deg, o.side});
        }
    }

    for (PlacerSide side : sides) {
        const double s_pen = side_penalty_um(side, target_side, side_pref);
        for (int ang : rots) {
            const double angle = static_cast<double>(ang);
            const ContactSiteGrid grid = build_contact_site_grid(
                board, floorplan, options, part_idx, target_pos, angle, side, active_mask,
                run_opts);
            if (!grid.valid || grid.sorted_xs.empty() || grid.sorted_ys.empty()) continue;

            if (stats) {
                stats->total_grid_sites +=
                    static_cast<std::uint64_t>(grid.sorted_xs.size()) * grid.sorted_ys.size();
            }

            const PartPoseState origin_pose{{0.0, 0.0}, angle, side};
            const Box local_cw = courtyard_at_pose(part, origin_pose);
            const std::vector<Box> local_lkos = keepouts_at_pose(part, origin_pose);

            for (double y : grid.sorted_ys) {
                if (stats) ++stats->rows_visited;
                for (double x : grid.sorted_xs) {
                    if (stats) ++stats->legality_checks_run;
                    const PartPoseState cand_pose{{x, y}, angle, side};
                    const Box cw{local_cw.x0 + x, local_cw.y0 + y, local_cw.x1 + x,
                                 local_cw.y1 + y};
                    if (!check_part_static_constraints(board, floorplan, options, ctx, part_idx,
                                                       cand_pose, cw)) {
                        continue;
                    }
                    std::vector<Box> world_lkos;
                    if (!local_lkos.empty()) {
                        world_lkos.reserve(local_lkos.size());
                        for (const Box& lko : local_lkos) {
                            world_lkos.push_back({lko.x0 + x, lko.y0 + y, lko.x1 + x, lko.y1 + y});
                        }
                    }
                    bool legal = true;
                    for (std::size_t j = 0; j < board.parts.size(); ++j) {
                        if (j == part_idx || j >= active_mask.size() || !active_mask[j]) continue;
                        const PlacerPart& other = board.parts[j];
                        const PartPoseState other_pose{other.pos_um, other.angle_deg, other.side};
                        if (!check_pair_constraints(board, floorplan, options, ctx, part_idx,
                                                    cand_pose, cw, world_lkos, j, other_pose,
                                                    active_cws[j])) {
                            legal = false;
                            break;
                        }
                    }
                    if (!legal) continue;

                    const double disp = norm(Vec2{x - target_pos.x, y - target_pos.y});
                    const double hpwl =
                        (run_opts.hpwl_weight > 0.0)
                            ? net_idx.incident_hpwl(board, part_idx, cand_pose)
                            : 0.0;
                    const double cost = disp + run_opts.hpwl_weight * hpwl + s_pen;
                    const LegalizePoseKey key = make_pose_key(cost, disp, side, angle, {x, y});
                    if (!best.found || key < best.key) {
                        best.found = true;
                        best.pos_um = {x, y};
                        best.angle_deg = angle;
                        best.side = side;
                        best.cost_um = cost;
                        best.disp_um = disp;
                        best.key = key;
                    }
                }
            }
        }
    }
    return best;
}

LegalizePose find_best_legal_pose_pruned(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                         const PlacerOptions& options, std::size_t part_idx,
                                         Vec2 target_pos, double target_angle_deg,
                                         PlacerSide target_side,
                                         const std::vector<std::uint8_t>& active_mask,
                                         const LegalizeRunOptions& run_opts,
                                         LegalizeRunStats* stats) {
    if (part_idx >= board.parts.size() || !board.has_valid_outline()) return {};
    const LegalizeContext ctx = LegalizeContext::build(board, floorplan, options);
    const IncidentNetIndex net_idx = IncidentNetIndex::build(board);

    Box domain = board.outline_bbox();
    ActiveSpatialIndex spatial(domain, board.parts.size());
    for (std::size_t j = 0; j < board.parts.size(); ++j) {
        if (j == part_idx || j >= active_mask.size() || !active_mask[j]) continue;
        const PlacerPart& o = board.parts[j];
        const PartPoseState op{o.pos_um, o.angle_deg, o.side};
        spatial.insert(j, courtyard_at_pose(o, op), collision_bounds_at_pose(o, op));
    }

    return find_best_pose_pruned_impl(board, floorplan, options, ctx, net_idx, spatial, part_idx,
                                      target_pos, target_angle_deg, target_side, active_mask,
                                      run_opts, stats);
}

// --- Full-board legalizers ---

LegalizeBoardResult legalize_board_reference(PlacerBoard& board, const FloorplanSpec& floorplan,
                                             const PlacerOptions& options,
                                             const LegalizeRunOptions& run_opts) {
    LegalizeBoardResult result;
    if (!board.has_valid_outline()) {
        result.ok = false;
        return result;
    }

    const std::vector<std::size_t> order = ordered_movable_indices(board, floorplan, options);
    const std::size_t n = board.parts.size();
    std::vector<std::uint8_t> active(n, std::uint8_t{1});
    for (std::size_t idx : order) active[idx] = 0;

    result.movable_parts = static_cast<int>(order.size());
    for (std::size_t idx : order) {
        PlacerPart& part = board.parts[idx];
        const LegalizePose pose = find_best_legal_pose_reference(
            board, floorplan, options, idx, part.pos_um, part.angle_deg, part.side, active,
            run_opts, &result.stats);
        if (pose.found) {
            part.pos_um = pose.pos_um;
            part.angle_deg = pose.angle_deg;
            part.side = pose.side;
            active[idx] = 1;
            ++result.placed_parts;
        } else {
            result.unplaced_parts.push_back(part.ref);
            result.ok = false;
        }
    }
    return result;
}

LegalizeBoardResult legalize_board_pruned(PlacerBoard& board, const FloorplanSpec& floorplan,
                                          const PlacerOptions& options,
                                          const LegalizeRunOptions& run_opts) {
    LegalizeBoardResult result;
    if (!board.has_valid_outline()) {
        result.ok = false;
        return result;
    }

    const std::vector<std::size_t> order = ordered_movable_indices(board, floorplan, options);
    const std::size_t n = board.parts.size();
    std::vector<std::uint8_t> active(n, std::uint8_t{1});
    for (std::size_t idx : order) active[idx] = 0;

    const LegalizeContext ctx = LegalizeContext::build(board, floorplan, options);
    const IncidentNetIndex net_idx = IncidentNetIndex::build(board);
    ActiveSpatialIndex spatial(board.outline_bbox(), n);
    for (std::size_t j = 0; j < n; ++j) {
        if (!active[j]) continue;
        const PlacerPart& o = board.parts[j];
        const PartPoseState op{o.pos_um, o.angle_deg, o.side};
        spatial.insert(j, courtyard_at_pose(o, op), collision_bounds_at_pose(o, op));
    }

    result.movable_parts = static_cast<int>(order.size());
    for (std::size_t idx : order) {
        PlacerPart& part = board.parts[idx];
        const LegalizePose pose = find_best_pose_pruned_impl(
            board, floorplan, options, ctx, net_idx, spatial, idx, part.pos_um, part.angle_deg,
            part.side, active, run_opts, &result.stats);
        if (pose.found) {
            part.pos_um = pose.pos_um;
            part.angle_deg = pose.angle_deg;
            part.side = pose.side;
            active[idx] = 1;
            const PartPoseState placed_pose{pose.pos_um, pose.angle_deg, pose.side};
            spatial.insert(idx, courtyard_at_pose(part, placed_pose),
                           collision_bounds_at_pose(part, placed_pose));
            ++result.placed_parts;
        } else {
            result.unplaced_parts.push_back(part.ref);
            result.ok = false;
        }
    }
    return result;
}

// --- PlacementSharedState ---

PlacementSharedState PlacementSharedState::build(const PlacerBoard& board,
                                                 const PlacerOptions& options) {
    PlacementSharedState st;
    const std::size_t n = board.parts.size();
    st.poses_.resize(n);
    st.courtyards_.resize(n);
    st.collisions_.resize(n);
    st.part_nets_.resize(n);

    st.domain_ = board.has_valid_outline() ? board.outline_bbox() : Box{0.0, 0.0, 1000.0, 1000.0};
    for (std::size_t i = 0; i < n; ++i) {
        const PlacerPart& p = board.parts[i];
        st.poses_[i] = {p.pos_um, p.angle_deg, p.side};
        st.courtyards_[i] = courtyard_at_pose(p, st.poses_[i]);
        st.collisions_[i] = collision_bounds_at_pose(p, st.poses_[i]);
        st.domain_.add(st.collisions_[i]);
    }
    if (st.domain_.x1 - st.domain_.x0 <= kCoordEps) {
        st.domain_.x0 = 0.0;
        st.domain_.x1 = 1000.0;
    }
    if (st.domain_.y1 - st.domain_.y0 <= kCoordEps) {
        st.domain_.y0 = 0.0;
        st.domain_.y1 = 1000.0;
    }

    st.grid_side_ =
        std::max(1, static_cast<int>(std::sqrt(static_cast<double>(std::max<std::size_t>(1, n)))));
    st.grid_bins_.resize(static_cast<std::size_t>(st.grid_side_ * st.grid_side_));
    st.y_strips_.resize(static_cast<std::size_t>(st.grid_side_));
    st.max_pair_margin_um_ =
        std::max(options.courtyard_margin_um, board.rules ? board.rules->widest_gap_um() : 0.0);
    for (const PlacerNet& net : board.nets) {
        st.max_pair_margin_um_ = std::max(st.max_pair_margin_um_, net.min_clearance_um);
    }

    for (std::size_t i = 0; i < n; ++i) {
        st.grid_insert(i, st.collisions_[i]);
    }

    // Build canonical sorted nets and initial per-net HPWL.
    std::map<std::string, double> weights;
    std::map<std::string, double> clearances;
    for (const PlacerNet& net : board.nets) {
        weights[net.name] = net.weight;
        clearances[net.name] = net.min_clearance_um;
    }
    std::map<std::string, std::vector<NetPinRef>> by_net;
    for (std::size_t i = 0; i < n; ++i) {
        const PlacerPart& p = board.parts[i];
        for (std::size_t ki = 0; ki < p.pins.size(); ++ki) {
            if (!p.pins[ki].net_name.empty()) {
                by_net[p.pins[ki].net_name].push_back({i, ki});
            }
        }
    }
    st.total_weighted_hpwl_ = 0.0;
    for (auto& [name, pins] : by_net) {
        SharedNet sn;
        sn.name = name;
        const auto wit = weights.find(name);
        sn.weight = (wit != weights.end()) ? std::max(0.0, wit->second) : 1.0;
        const auto cit = clearances.find(name);
        sn.min_clearance_um = (cit != clearances.end()) ? std::max(0.0, cit->second) : 0.0;
        sn.pins = std::move(pins);
        if (sn.pins.size() >= 2 && sn.weight > 0.0) {
            double min_x = std::numeric_limits<double>::infinity();
            double max_x = -std::numeric_limits<double>::infinity();
            double min_y = std::numeric_limits<double>::infinity();
            double max_y = -std::numeric_limits<double>::infinity();
            for (const NetPinRef& pr : sn.pins) {
                const Vec2 wp = transform_point_at_pose(
                    st.poses_[pr.part_idx], board.parts[pr.part_idx].pins[pr.pin_idx].local_pos_um);
                min_x = std::min(min_x, wp.x);
                max_x = std::max(max_x, wp.x);
                min_y = std::min(min_y, wp.y);
                max_y = std::max(max_y, wp.y);
            }
            sn.cached_hpwl_um = sn.weight * ((max_x - min_x) + (max_y - min_y));
        }
        const std::size_t ni = st.nets_.size();
        std::vector<std::size_t> seen;
        for (const NetPinRef& pr : sn.pins) {
            if (std::find(seen.begin(), seen.end(), pr.part_idx) == seen.end()) {
                seen.push_back(pr.part_idx);
                st.part_nets_[pr.part_idx].push_back(ni);
            }
        }
        st.total_weighted_hpwl_ += sn.cached_hpwl_um;
        st.nets_.push_back(std::move(sn));
    }

    // Reset mutation counters so only post-build mutations are counted.
    st.counters_ = {};
    return st;
}

void PlacementSharedState::grid_insert(std::size_t part_idx, const Box& box) {
    auto bin_coord = [&](double v, double lo, double hi) {
        const double t = (v - lo) / (hi - lo);
        return static_cast<int>(std::clamp(t * grid_side_, 0.0, static_cast<double>(grid_side_ - 1)));
    };
    const int x0 = bin_coord(box.x0, domain_.x0, domain_.x1);
    const int x1 = bin_coord(box.x1, domain_.x0, domain_.x1);
    const int y0 = bin_coord(box.y0, domain_.y0, domain_.y1);
    const int y1 = bin_coord(box.y1, domain_.y0, domain_.y1);
    if ((x1 - x0 + 1) * (y1 - y0 + 1) <= 64) {
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                grid_bins_[static_cast<std::size_t>(y * grid_side_ + x)].push_back(part_idx);
            }
        }
    } else {
        large_parts_.push_back(part_idx);
    }
    for (int y = y0; y <= y1; ++y) {
        y_strips_[static_cast<std::size_t>(y)].push_back(part_idx);
    }
}

void PlacementSharedState::grid_remove(std::size_t part_idx, const Box& box) {
    auto bin_coord = [&](double v, double lo, double hi) {
        const double t = (v - lo) / (hi - lo);
        return static_cast<int>(std::clamp(t * grid_side_, 0.0, static_cast<double>(grid_side_ - 1)));
    };
    const int x0 = bin_coord(box.x0, domain_.x0, domain_.x1);
    const int x1 = bin_coord(box.x1, domain_.x0, domain_.x1);
    const int y0 = bin_coord(box.y0, domain_.y0, domain_.y1);
    const int y1 = bin_coord(box.y1, domain_.y0, domain_.y1);
    if ((x1 - x0 + 1) * (y1 - y0 + 1) <= 64) {
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                std::erase(grid_bins_[static_cast<std::size_t>(y * grid_side_ + x)], part_idx);
            }
        }
    } else {
        std::erase(large_parts_, part_idx);
    }
    for (int y = y0; y <= y1; ++y) {
        std::erase(y_strips_[static_cast<std::size_t>(y)], part_idx);
    }
}

void PlacementSharedState::query_spatial_box(const Box& query_box,
                                             std::vector<std::size_t>& out_parts) const {
    out_parts.clear();
    auto bin_coord = [&](double v, double lo, double hi) {
        const double t = (v - lo) / (hi - lo);
        return static_cast<int>(std::clamp(t * grid_side_, 0.0, static_cast<double>(grid_side_ - 1)));
    };
    const int x0 = bin_coord(query_box.x0, domain_.x0, domain_.x1);
    const int x1 = bin_coord(query_box.x1, domain_.x0, domain_.x1);
    const int y0 = bin_coord(query_box.y0, domain_.y0, domain_.y1);
    const int y1 = bin_coord(query_box.y1, domain_.y0, domain_.y1);
    if ((x1 - x0 + 1) * (y1 - y0 + 1) <= 64) {
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const auto& bin = grid_bins_[static_cast<std::size_t>(y * grid_side_ + x)];
                out_parts.insert(out_parts.end(), bin.begin(), bin.end());
            }
        }
        out_parts.insert(out_parts.end(), large_parts_.begin(), large_parts_.end());
        std::sort(out_parts.begin(), out_parts.end());
        out_parts.erase(std::unique(out_parts.begin(), out_parts.end()), out_parts.end());
    } else {
        out_parts.resize(poses_.size());
        std::iota(out_parts.begin(), out_parts.end(), std::size_t{0});
    }
}

void PlacementSharedState::query_y_band(double y0_um, double y1_um,
                                        std::vector<std::size_t>& out_parts) const {
    out_parts.clear();
    auto bin_y = [&](double v) {
        const double t = (v - domain_.y0) / (domain_.y1 - domain_.y0);
        return static_cast<int>(std::clamp(t * grid_side_, 0.0, static_cast<double>(grid_side_ - 1)));
    };
    const int y0 = bin_y(y0_um);
    const int y1 = bin_y(y1_um);
    for (int y = y0; y <= y1; ++y) {
        const auto& strip = y_strips_[static_cast<std::size_t>(y)];
        out_parts.insert(out_parts.end(), strip.begin(), strip.end());
    }
    std::sort(out_parts.begin(), out_parts.end());
    out_parts.erase(std::unique(out_parts.begin(), out_parts.end()), out_parts.end());
}

void PlacementSharedState::apply_part_commit(std::size_t part_idx, const PartPoseState& new_pose,
                                             const Box& new_courtyard, const Box& new_collision) {
    grid_remove(part_idx, collisions_[part_idx]);
    poses_[part_idx] = new_pose;
    courtyards_[part_idx] = new_courtyard;
    collisions_[part_idx] = new_collision;
    grid_insert(part_idx, new_collision);
    ++counters_.pose_writes;
    ++counters_.spatial_grid_writes;
}

void PlacementSharedState::apply_net_commit(std::size_t net_idx, double new_hpwl_um) {
    nets_[net_idx].cached_hpwl_um = new_hpwl_um;
    ++counters_.net_state_writes;
}

double PlacementSharedState::recompute_exact_total_hpwl() const {
    double sum = 0.0;
    for (const SharedNet& sn : nets_) {
        sum += sn.cached_hpwl_um;
    }
    return sum;
}

void PlacementSharedState::sync_to_board(PlacerBoard& board) const {
    const std::size_t n = std::min(board.parts.size(), poses_.size());
    for (std::size_t i = 0; i < n; ++i) {
        board.parts[i].pos_um = poses_[i].pos_um;
        board.parts[i].angle_deg = poses_[i].angle_deg;
        board.parts[i].side = poses_[i].side;
    }
}

// --- TrialMoveStaging ---

TrialMoveStaging::TrialMoveStaging(std::size_t part_count, std::size_t net_count)
    : part_epoch_(part_count, 0), part_slot_(part_count, 0), net_epoch_(net_count, 0) {}

void TrialMoveStaging::reset_for_state(const PlacementSharedState& shared) {
    if (part_epoch_.size() < shared.part_count()) {
        part_epoch_.assign(shared.part_count(), 0);
        part_slot_.assign(shared.part_count(), 0);
    }
    if (net_epoch_.size() < shared.net_count()) {
        net_epoch_.assign(shared.net_count(), 0);
    }
    begin_trial();
}

void TrialMoveStaging::begin_trial() {
    ++epoch_;
    if (epoch_ == 0) {
        std::fill(part_epoch_.begin(), part_epoch_.end(), 0);
        std::fill(net_epoch_.begin(), net_epoch_.end(), 0);
        epoch_ = 1;
    }
    moves_.clear();
    net_deltas_.clear();
    evaluated_ = false;
    last_legal_ = false;
}

void TrialMoveStaging::stage_part(const PlacementSharedState& shared, const PlacerBoard& board,
                                  std::size_t part_idx, const PartPoseState& new_pose) {
    if (part_idx >= shared.part_count() || part_idx >= board.parts.size()) return;
    if (part_epoch_.size() < shared.part_count()) {
        part_epoch_.resize(shared.part_count(), 0);
        part_slot_.resize(shared.part_count(), 0);
    }
    const PlacerPart& part = board.parts[part_idx];
    const Box cw = courtyard_at_pose(part, new_pose);
    const Box col = collision_bounds_at_pose(part, new_pose);
    evaluated_ = false;
    last_legal_ = false;
    if (part_epoch_[part_idx] == epoch_) {
        StagedPartDelta& slot = moves_[part_slot_[part_idx]];
        slot.pose = new_pose;
        slot.courtyard_um = cw;
        slot.collision_um = col;
        return;
    }
    part_epoch_[part_idx] = epoch_;
    part_slot_[part_idx] = moves_.size();
    moves_.push_back({part_idx, new_pose, cw, col});
}

void TrialMoveStaging::stage_swap(const PlacementSharedState& shared, const PlacerBoard& board,
                                  std::size_t part_a, std::size_t part_b, bool swap_side) {
    if (part_a >= shared.part_count() || part_b >= shared.part_count() || part_a == part_b) return;
    const PartPoseState pose_a = effective_pose(shared, part_a);
    const PartPoseState pose_b = effective_pose(shared, part_b);
    PartPoseState next_a = pose_a;
    PartPoseState next_b = pose_b;
    next_a.pos_um = pose_b.pos_um;
    next_b.pos_um = pose_a.pos_um;
    if (swap_side) {
        next_a.side = pose_b.side;
        next_b.side = pose_a.side;
    }
    stage_part(shared, board, part_a, next_a);
    stage_part(shared, board, part_b, next_b);
}

bool TrialMoveStaging::is_staged(std::size_t part_idx) const {
    return part_idx < part_epoch_.size() && part_epoch_[part_idx] == epoch_;
}

const PartPoseState& TrialMoveStaging::effective_pose(const PlacementSharedState& shared,
                                                      std::size_t part_idx) const {
    if (is_staged(part_idx)) return moves_[part_slot_[part_idx]].pose;
    return shared.pose(part_idx);
}

const Box& TrialMoveStaging::effective_courtyard(const PlacementSharedState& shared,
                                                 std::size_t part_idx) const {
    if (is_staged(part_idx)) return moves_[part_slot_[part_idx]].courtyard_um;
    return shared.courtyard(part_idx);
}

TrialMoveEvaluation TrialMoveStaging::evaluate(const PlacementSharedState& shared,
                                               const PlacerBoard& board,
                                               const FloorplanSpec& floorplan,
                                               const PlacerOptions& options,
                                               const std::vector<std::uint8_t>& active_mask) {
    TrialMoveEvaluation eval;
    eval.new_total_hpwl_um = shared.total_weighted_hpwl();
    net_deltas_.clear();
    evaluated_ = true;
    last_legal_ = false;

    if (moves_.empty()) {
        eval.legal = true;
        last_legal_ = true;
        return eval;
    }

    const LegalizeContext ctx = LegalizeContext::build(board, floorplan, options);
    const double query_pad = std::max(shared.max_pair_margin_um(), ctx.max_pair_margin_um) + kCoordEps;

    // 1. Verify static constraints and pairwise legality against non-staged active parts
    //    (read-only query against shared spatial grid) and against all other staged parts.
    for (std::size_t mi = 0; mi < moves_.size(); ++mi) {
        const StagedPartDelta& ma = moves_[mi];
        if (board.parts[ma.part_idx].locked) return eval;
        if (!check_part_static_constraints(board, floorplan, options, ctx, ma.part_idx, ma.pose,
                                           ma.courtyard_um)) {
            return eval;
        }
        const std::vector<Box> lko_a = keepouts_at_pose(board.parts[ma.part_idx], ma.pose);

        // Check against committed non-staged neighbors via read-only spatial query.
        shared.query_spatial_box(ma.collision_um.inflated(query_pad), scratch_neighbors_);
        for (std::size_t j : scratch_neighbors_) {
            if (j == ma.part_idx || j >= active_mask.size() || !active_mask[j]) continue;
            if (is_staged(j)) continue;  // Staged parts are checked below at their new poses.
            if (!check_pair_constraints(board, floorplan, options, ctx, ma.part_idx, ma.pose,
                                        ma.courtyard_um, lko_a, j, shared.pose(j),
                                        shared.courtyard(j))) {
                return eval;
            }
        }

        // Check against all other staged parts at their new poses.
        for (std::size_t mj = mi + 1; mj < moves_.size(); ++mj) {
            const StagedPartDelta& mb = moves_[mj];
            if (!check_pair_constraints(board, floorplan, options, ctx, ma.part_idx, ma.pose,
                                        ma.courtyard_um, lko_a, mb.part_idx, mb.pose,
                                        mb.courtyard_um)) {
                return eval;
            }
        }
    }

    // 2. Compute exact incremental HPWL delta over only unique nets incident to staged parts.
    if (net_epoch_.size() < shared.net_count()) {
        net_epoch_.resize(shared.net_count(), 0);
    }
    double delta_hpwl = 0.0;
    for (const StagedPartDelta& m : moves_) {
        for (std::size_t ni : shared.part_nets(m.part_idx)) {
            if (net_epoch_[ni] == epoch_) continue;
            net_epoch_[ni] = epoch_;
            const PlacementSharedState::SharedNet& sn = shared.net(ni);
            double new_hpwl = 0.0;
            if (sn.pins.size() >= 2 && sn.weight > 0.0) {
                double min_x = std::numeric_limits<double>::infinity();
                double max_x = -std::numeric_limits<double>::infinity();
                double min_y = std::numeric_limits<double>::infinity();
                double max_y = -std::numeric_limits<double>::infinity();
                for (const PlacementSharedState::NetPinRef& pr : sn.pins) {
                    const PartPoseState& pstate = effective_pose(shared, pr.part_idx);
                    const Vec2 wp = transform_point_at_pose(
                        pstate, board.parts[pr.part_idx].pins[pr.pin_idx].local_pos_um);
                    min_x = std::min(min_x, wp.x);
                    max_x = std::max(max_x, wp.x);
                    min_y = std::min(min_y, wp.y);
                    max_y = std::max(max_y, wp.y);
                }
                new_hpwl = sn.weight * ((max_x - min_x) + (max_y - min_y));
            }
            delta_hpwl += (new_hpwl - sn.cached_hpwl_um);
            net_deltas_.push_back({ni, new_hpwl});
        }
    }

    eval.legal = true;
    eval.hpwl_delta_um = delta_hpwl;
    eval.new_total_hpwl_um = shared.total_weighted_hpwl() + delta_hpwl;
    eval.nets_evaluated = net_deltas_.size();
    last_legal_ = true;
    return eval;
}

void TrialMoveStaging::discard() { begin_trial(); }

bool TrialMoveStaging::commit(PlacementSharedState& shared, PlacerBoard* board) {
    if (moves_.empty()) return false;
    for (const StagedPartDelta& m : moves_) {
        shared.apply_part_commit(m.part_idx, m.pose, m.courtyard_um, m.collision_um);
        if (board != nullptr && m.part_idx < board->parts.size()) {
            board->parts[m.part_idx].pos_um = m.pose.pos_um;
            board->parts[m.part_idx].angle_deg = m.pose.angle_deg;
            board->parts[m.part_idx].side = m.pose.side;
        }
    }
    if (evaluated_ && last_legal_) {
        for (const StagedNetDelta& nd : net_deltas_) {
            shared.apply_net_commit(nd.net_idx, nd.new_hpwl_um);
        }
    } else if (board != nullptr) {
        // Compute touched net HPWL when commit is called without prior evaluate().
        if (net_epoch_.size() < shared.net_count()) {
            net_epoch_.resize(shared.net_count(), 0);
        }
        for (const StagedPartDelta& m : moves_) {
            for (std::size_t ni : shared.part_nets(m.part_idx)) {
                if (net_epoch_[ni] == epoch_) continue;
                net_epoch_[ni] = epoch_;
                const PlacementSharedState::SharedNet& sn = shared.net(ni);
                double new_hpwl = 0.0;
                if (sn.pins.size() >= 2 && sn.weight > 0.0) {
                    double min_x = std::numeric_limits<double>::infinity();
                    double max_x = -std::numeric_limits<double>::infinity();
                    double min_y = std::numeric_limits<double>::infinity();
                    double max_y = -std::numeric_limits<double>::infinity();
                    for (const PlacementSharedState::NetPinRef& pr : sn.pins) {
                        const PartPoseState& pstate = shared.pose(pr.part_idx);
                        const Vec2 wp = transform_point_at_pose(
                            pstate, board->parts[pr.part_idx].pins[pr.pin_idx].local_pos_um);
                        min_x = std::min(min_x, wp.x);
                        max_x = std::max(max_x, wp.x);
                        min_y = std::min(min_y, wp.y);
                        max_y = std::max(max_y, wp.y);
                    }
                    new_hpwl = sn.weight * ((max_x - min_x) + (max_y - min_y));
                }
                shared.apply_net_commit(ni, new_hpwl);
            }
        }
    }
    shared.total_weighted_hpwl_ = shared.recompute_exact_total_hpwl();
    ++shared.counters_.commits;
    begin_trial();
    return true;
}

std::vector<TrialMoveEvaluation> evaluate_trial_proposals_parallel(
    const PlacementSharedState& shared, const PlacerBoard& board, const FloorplanSpec& floorplan,
    const PlacerOptions& options, const std::vector<std::uint8_t>& active_mask,
    const std::vector<TrialMoveProposal>& proposals, int num_threads) {
    const std::size_t total = proposals.size();
    std::vector<TrialMoveEvaluation> results(total);
    if (total == 0) return results;

    const int threads =
        std::clamp(num_threads, 1, static_cast<int>(std::min<std::size_t>(total, 32)));
    auto worker = [&](std::size_t begin_idx, std::size_t end_idx) {
        TrialMoveStaging staging(shared.part_count(), shared.net_count());
        for (std::size_t i = begin_idx; i < end_idx; ++i) {
            staging.begin_trial();
            for (const auto& [part_idx, pose] : proposals[i].moves) {
                staging.stage_part(shared, board, part_idx, pose);
            }
            results[i] = staging.evaluate(shared, board, floorplan, options, active_mask);
            staging.discard();
        }
    };

    if (threads == 1) {
        worker(0, total);
        return results;
    }

    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(threads));
    const std::size_t chunk = (total + static_cast<std::size_t>(threads) - 1) /
                              static_cast<std::size_t>(threads);
    for (int t = 0; t < threads; ++t) {
        const std::size_t b = static_cast<std::size_t>(t) * chunk;
        if (b >= total) break;
        const std::size_t e = std::min(total, b + chunk);
        pool.emplace_back(worker, b, e);
    }
    for (std::thread& th : pool) th.join();
    return results;
}

}  // namespace kr
