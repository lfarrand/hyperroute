// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board_measure.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "insulation_surface.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr::measure {
namespace {

bool finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }
bool finite(Vec3 p) { return finite(Vec2{p.x, p.y}) && std::isfinite(p.z); }

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 scale(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot3(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross3(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// Keep the first edge at equal distances. Clamp a projection outside the face to its rim.
std::optional<Vec3> on_triangle(const Triangle& t, Vec3 p) {
    const Vec3 n = cross3(sub(t.b, t.a), sub(t.c, t.a));
    const double area2 = dot3(n, n);
    if (!std::isfinite(area2) || area2 <= 0) return {};
    const Vec3 q = sub(p, scale(n, dot3(sub(p, t.a), n) / area2));
    bool inside = true;
    Vec3 nearest = t.a;
    for (auto [a, b] : {std::pair{t.a, t.b}, {t.b, t.c}, {t.c, t.a}}) {
        const Vec3 d = sub(b, a);
        if (dot3(cross3(d, sub(q, a)), n) < 0) inside = false;
        const Vec3 r = add(a, scale(d, std::clamp(dot3(sub(p, a), d) / dot3(d, d), 0.0, 1.0)));
        if (dot3(sub(p, r), sub(p, r)) < dot3(sub(p, nearest), sub(p, nearest))) nearest = r;
    }
    return inside ? q : nearest;
}

Vec2 segment(Vec2 p, Vec2 a, Vec2 b) {
    const auto d = b - a;
    return dot(d, d) == 0 ? a : a + d * std::clamp(dot(p - a, d) / dot(d, d), 0.0, 1.0);
}

std::optional<Vec2> on_shape(const Shape& s, Vec2 p, bool face) {
    if (!s.holes.empty()) return {};  // Item 247 needs solid copper shapes.
    if (s.kind == Shape::Kind::Polygon) {
        if (s.pts.size() < 3 || !std::all_of(s.pts.begin(), s.pts.end(), [](Vec2 v) { return finite(v); }))
            return {};
        Vec2 best = s.pts.front();
        double twice_area = 0;
        for (std::size_t i = 0; i < s.pts.size(); ++i) {
            const auto a = s.pts[i], b = s.pts[(i + 1) % s.pts.size()];
            twice_area += cross(a - s.pts.front(), b - s.pts.front());
            const Vec2 q = segment(p, a, b);
            if (dot(p - q, p - q) < dot(p - best, p - best)) best = q;
        }
        if (!std::isfinite(twice_area) || twice_area == 0) return {};
        return face && point_in_polygon(p, s.pts) ? p : best;
    }
    if (!finite(s.a) || !finite(s.b) || !std::isfinite(s.r) || s.r < 0) return {};
    const auto b = s.kind == Shape::Kind::Circle ? s.a : s.b;
    const auto centre = segment(p, s.a, b);
    const auto d = p - centre;
    const double length = norm(d);
    if (face && length <= s.r) return p;
    if (length > 0) return centre + d * (s.r / length);
    // On the axis, use the left normal. At a circle centre, use positive X.
    const auto axis = b - s.a;
    return centre + (norm(axis) > 0 ? Vec2{-axis.y, axis.x} * (s.r / norm(axis)) : Vec2{s.r, 0});
}

struct Snap {
    Vec3 position;
    Shape shape;
    std::optional<Side> side;
};

std::optional<Snap> snap(const Pick& pick, double half) {
    const auto p = pick.target_um;
    if (!finite(p)) return {};
    if (const auto* model = std::get_if<ModelFace>(&pick.feature)) {
        if (!model->triangle) return {};
        const auto q = on_triangle(*model->triangle, p);
        if (!q || !finite(*q)) return {};
        return Snap{*q, Shape::circle({q->x, q->y}, 0), {}};
    }
    Side side;
    std::optional<Vec2> q;
    const auto* edge = std::get_if<Edge>(&pick.feature);
    if (edge) {
        side = edge->side;
        q = on_shape(edge->shape, {p.x, p.y}, false);
    } else if (const auto* face = std::get_if<BoardFace>(&pick.feature)) {
        side = face->side;
        q = on_shape(face->region, {p.x, p.y}, true);
    } else {
        const auto point = std::get<Point>(pick.feature);
        side = point.side;
        q = point.position;
    }
    if (!q || !finite(*q)) return {};
    return Snap{{q->x, q->y, side == Side::Front ? half : -half},
                edge ? edge->shape : Shape::circle(*q, 0), side};
}

detail::SurfaceCopper copper(const Snap& s) {
    return {s.shape, s.shape.bbox(), 0, s.side == Side::Front, s.side == Side::Back, {}, {}};
}

bool valid(std::optional<double> mm) {
    return !mm || (*mm > 0 && std::isfinite(*mm * 1000));
}

// Use the same precision as audit_insulation. A change of unit cannot change a decision.
double audit_mm(double um) { return std::round(um * 1e6) / 1e9; }

}  // namespace

Result between(const KiCadPcb& board, const Pick& from, const Pick& to, const Limits& limits, Unit unit) {
    Result out;
    out.unit = unit == Unit::Mm ? "mm" : unit == Unit::Mil ? "mil" : "um";
    const double um_per_unit = unit == Unit::Mm ? 1000 : unit == Unit::Mil ? 25.4 : 1;
    const auto display = [=](double mm) { return unit == Unit::Mm ? mm : mm * 1000 / um_per_unit; };
    if (valid(limits.clearance_mm) && limits.clearance_mm) out.clearance.limit = display(*limits.clearance_mm);
    if (valid(limits.creepage_mm) && limits.creepage_mm) out.creepage.limit = display(*limits.creepage_mm);

    const auto thickness = board.stackup.board_thickness_um;
    const bool known = thickness && std::isfinite(*thickness) && *thickness > 0;
    // A common face needs only a local Z reference if the thickness is missing.
    const double half = known ? *thickness / 2 : 0;
    const auto a = snap(from, half), b = snap(to, half);
    if (!a || !b) {
        out.unknown_reasons.emplace_back("A model is missing or the selection has invalid geometry.");
        return out;
    }
    if (!known && a->side != b->side) {
        out.unknown_reasons.emplace_back("The board thickness is unknown.");
        return out;
    }
    const auto d = sub(b->position, a->position);
    Vec2 first, last;
    const double gap = detail::closest_points_shape_shape(a->shape, 0, b->shape, 0, first, last);
    if (!std::isfinite(dot3(d, d)) || !std::isfinite(gap)) {
        out.unknown_reasons.emplace_back("The distance is outside the measurement range.");
        return out;
    }
    out.geometry = Geometry{a->position, b->position, d.x / um_per_unit, d.y / um_per_unit, d.z / um_per_unit,
                            std::sqrt(dot3(d, d)) / um_per_unit, std::hypot(gap, d.z) / um_per_unit};
    if (!a->side || !b->side) {
        out.unknown_reasons.emplace_back("Item 247 does not cover the model surface.");
        return out;
    }
    if (!valid(limits.clearance_mm) || !valid(limits.creepage_mm) || !valid(limits.min_slot_width_mm)) {
        out.unknown_reasons.emplace_back("A rule limit is invalid.");
        return out;
    }

    const std::vector<detail::SurfaceCopper> left{copper(*a)}, right{copper(*b)};
    const auto air = detail::shortest_outer_air_gap(left, right);
    if (air.a) out.clearance.value = display(audit_mm(air.um));
    else out.unknown_reasons.emplace_back("The points do not share an outer face.");
    std::optional<double> width;
    if (limits.min_slot_width_mm) width = *limits.min_slot_width_mm * 1000;
    auto path = detail::shortest_surface_path(detail::build_board_surface_model(board), left, right, width);
    if (!path.covered || !path.distance_um || !std::isfinite(*path.distance_um)) {
        if (path.needs_slot_width) out.unknown_reasons.emplace_back("Specify the minimum slot width.");
        out.unknown_reasons.insert(out.unknown_reasons.end(), path.uncovered.begin(), path.uncovered.end());
        return out;
    }
    out.surface_path = std::move(path.path);
    const double mm = audit_mm(*path.distance_um);
    out.creepage.value = display(mm);
    if (limits.creepage_mm)
        out.creepage.result = mm < *limits.creepage_mm ? InsulationResult::Fail : InsulationResult::Pass;
    if (air.a && limits.clearance_mm)
        out.clearance.result = audit_mm(air.um) < *limits.clearance_mm ? InsulationResult::Fail : InsulationResult::Pass;
    return out;
}

}  // namespace kr::measure
