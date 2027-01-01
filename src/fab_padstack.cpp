// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_padstack.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace kr {
FabPolygon chamfer_polygon(double width, double height, double bevel) {
    const double x = width / 2, y = height / 2;
    if (!(std::isfinite(width + height) && bevel > 0 && bevel < std::min(x, y)))
        throw std::invalid_argument("invalid land bevel");
    return {{-x + bevel, -y}, {x - bevel, -y}, {x, -y + bevel}, {x, y - bevel},
            {x - bevel, y}, {-x + bevel, y}, {-x, y - bevel}, {-x, -y + bevel}};
}

namespace {

using Issues = std::vector<FabPadstackIssue>;
using Polygons = std::vector<FabPolygon>;

bool identifier(std::string_view s) {
    return !s.empty() && s.size() <= 80 &&
           s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") == s.npos;
}

// The footprint writer resolves one nanometre. Reject non-finite, out of
// range and sub-grid dimensions before doing geometry or serialising them.
bool coordinate(double d) {
    return std::abs(d) <= 1e9 && std::abs(d * 1000 - std::round(d * 1000)) < 0.0001;
}
bool positive(double d) { return coordinate(d) && d >= 0.001; }
bool valid(FabFace face) { return face == FabFace::Front || face == FabFace::Back; }
bool valid(Vec2 p) { return coordinate(p.x) && coordinate(p.y); }
bool valid(FabSegment s) { return valid(s.start) && valid(s.end) && norm(s.end - s.start) > 0; }

bool simple(const FabPolygon& poly) {
    const auto n = poly.size();
    if (n < 3 || !std::all_of(poly.begin(), poly.end(), [](Vec2 p) { return valid(p); })) return false;
    double area = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = poly[i], b = poly[(i + 1) % n], c = poly[(i + 2) % n];
        if (norm(a - b) == 0 || (cross(a - b, c - b) == 0 && dot(a - b, c - b) > 0)) return false;
        area += cross(a - poly.front(), b - poly.front());
        for (auto j = i + 2; j < n; ++j)
            if ((i != 0 || j + 1 != n) && segments_intersect(a, b, poly[j], poly[(j + 1) % n])) return false;
    }
    return area != 0;
}

bool on_edge(const FabPolygon& outline, FabSegment span, double end_margin = 0) {
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const auto a = outline[i], b = outline[(i + 1) % outline.size()];
        if (dist_point_segment(span.start, a, b) < kZeroGap &&
            dist_point_segment(span.end, a, b) < kZeroGap &&
            norm(span.start - a) >= end_margin && norm(span.start - b) >= end_margin) return true;
    }
    return false;
}

double inner_radius(const FabLand& land) {
    if (land.shape == FabPadShape::CustomPoly) return dist_point_polyline_closed({}, land.polygon);
    return std::min(land.size.x, land.size.y) / 2;
}

bool valid_land(const FabLand& land) {
    const auto [w, h] = land.size;
    if (!positive(w) || !positive(h) || !coordinate(land.antipad_clearance) || land.antipad_clearance < 0)
        return false;
    if (land.shape != FabPadShape::CustomPoly && !land.polygon.empty()) return false;
    if (land.shape != FabPadShape::RoundRect && land.corner_radius != 0) return false;
    switch (land.shape) {
    case FabPadShape::Circle: return w == h;
    case FabPadShape::Oval:
    case FabPadShape::Rect: return true;
    case FabPadShape::RoundRect: return positive(land.corner_radius) && land.corner_radius <= inner_radius(land);
    case FabPadShape::CustomPoly:
        return w == h && simple(land.polygon) && point_in_polygon({}, land.polygon) &&
               inner_radius(land) >= w / 2;
    }
    return false;
}

// Exact point clearance to a rounded rectangle, also covering ovals and circles.
double copper_distance(Vec2 p, const FabLand& land) {
    if (land.shape == FabPadShape::CustomPoly) return dist_point_shape(p, Shape::polygon(land.polygon));
    const auto r = land.shape == FabPadShape::RoundRect || land.shape == FabPadShape::Rect
                       ? land.corner_radius : inner_radius(land);
    return std::max(0.0, norm({std::max(0.0, std::abs(p.x) - land.size.x / 2 + r),
                               std::max(0.0, std::abs(p.y) - land.size.y / 2 + r)}) - r);
}

FabPolygon strip_polygon(const FabPolygon& outline, FabSegment span, FabWrapStrip strip) {
    const auto dir = (span.end - span.start) * (1 / norm(span.end - span.start));
    const auto a = span.start + dir * strip.from;
    const auto b = std::abs(strip.to - norm(span.end - span.start)) <= 0.0005
                       ? span.end : span.start + dir * strip.to;
    Vec2 normal{-dir.y, dir.x};
    if (!point_in_polygon((a + b) * 0.5 + normal * 0.001, outline)) normal = normal * -1;
    return {a, b, b + normal * strip.width, a + normal * strip.width};
}

void audit_edges(const FabPadstackLibrary& lib, Issues& issues) {
    const auto board = Shape::polygon(lib.outline);
    for (const auto& edge : lib.edge_plating) {
        const auto span = edge.span;
        if (!valid(span) || !on_edge(lib.outline, span)) {
            issues.push_back({"edge", "edge.span"});
            continue;
        }
        const auto length = std::round(norm(span.end - span.start) * 1000) / 1000;
        for (const auto* face : {&edge.front, &edge.back}) {
            auto strips = *face;
            if (std::any_of(strips.begin(), strips.end(), [](auto strip) { return !coordinate(strip.from); })) {
                issues.push_back({"edge", "edge.strip"});
                continue;
            }
            std::sort(strips.begin(), strips.end(), [](auto a, auto b) { return a.from < b.from; });
            double covered = 0;
            for (const auto strip : strips) {
                if (strip.from < 0 || !coordinate(strip.to) ||
                    strip.to <= strip.from || strip.to > length + kZeroGap ||
                    !positive(strip.width) || strip.width < lib.rules.min_wrap_width) {
                    issues.push_back({"edge", "edge.strip"});
                    continue;
                }
                if (strip.from > covered + kZeroGap) issues.push_back({"edge", "edge.continuity"});
                covered = std::max(covered, strip.to);
                const auto shape = Shape::polygon(strip_polygon(lib.outline, span, strip));
                if (!point_in_shape(shape.pts[2], board) || !point_in_shape(shape.pts[3], board) ||
                    !point_in_shape((shape.pts[2] + shape.pts[3]) * 0.5, board))
                    issues.push_back({"edge", "edge.outside"});
                for (auto tab : lib.tabs_and_cutouts)
                    if (dist_segment_shape(tab.start, tab.end, shape) < lib.rules.min_edge_pullback)
                        issues.push_back({"edge", "edge.pullback"});
                for (const auto& [id, pad] : lib.pads)
                    for (const auto& cut : pad.recesses)
                        if (dist_point_shape(pad.at, shape) < cut.diameter / 2 + cut.copper_keepout)
                            issues.push_back({id, "recess.copper"});
            }
            if (covered + kZeroGap < length) issues.push_back({"edge", "edge.continuity"});
        }
    }
}

void audit_cuts(const FabPadstackLibrary& lib, const std::string& id, const FabPadstack& pad, Issues& issues) {
    if (pad.recesses.empty()) return;
    bool front = false, back = false;
    double remaining = lib.copper_z.back();
    for (const auto& cut : pad.recesses) {
        bool& used = cut.face == FabFace::Front ? front : back;
        if (!valid(cut.face) || used || !pad.hole || !pad.lands.empty() || !positive(cut.diameter) ||
            cut.diameter <= pad.hole->finished + pad.hole->tolerance || !positive(cut.depth) ||
            !coordinate(cut.tolerance) || cut.tolerance < 0 || cut.tolerance >= cut.depth) {
            issues.push_back({id, "recess.spec"});
            continue;
        }
        used = true;
        double depth = cut.depth;
        if (cut.kind == FabCut::Countersink) {
            // 1 / (2 tan(included_angle / 2)), fixed to avoid libm variation.
            const double factor = cut.angle_deg == 82 ? 0.575184203610505 :
                                  cut.angle_deg == 90 ? 0.5 :
                                  cut.angle_deg == 100 ? 0.41954981558864 : 0;
            const auto cone = (cut.diameter - pad.hole->finished) * factor;
            if (!factor || std::abs(cone - cut.depth) > 0.5)
                issues.push_back({id, "recess.cone"});
            depth = std::max(depth, cone + pad.hole->tolerance * factor);
        } else if ((cut.kind != FabCut::Counterbore && cut.kind != FabCut::Backspotface) ||
                   cut.angle_deg != 0 ||
                   (cut.kind == FabCut::Backspotface && cut.face != FabFace::Back)) {
            issues.push_back({id, "recess.flat"});
        }
        remaining -= depth + cut.tolerance;
        if (!positive(cut.copper_keepout) || cut.copper_keepout < lib.rules.min_recess_clearance)
            issues.push_back({id, "recess.keepout"});
        for (const auto& [other, q] : lib.pads) {
            if (other == id) continue;
            for (const auto& [layer, land] : q.lands)
                if (valid_land(land) && copper_distance(pad.at - q.at, land) < cut.diameter / 2 + cut.copper_keepout) {
                    issues.push_back({id, "recess.copper"});
                    break;
                }
        }
    }
    if (remaining + kZeroGap < lib.rules.min_wall) issues.push_back({id, "recess.wall"});
}

double drill_depth(const FabPadstackLibrary& lib, const FabBackdrill& drill) {
    const auto z = lib.copper_z[drill.stop_layer];
    return (drill.face == FabFace::Front ? z : lib.copper_z.back() - z) - drill.residual_stub;
}

void audit_hole(const FabPadstackLibrary& lib, const std::string& id, const FabPadstack& pad, Issues& issues) {
    const auto& rules = lib.rules;
    const bool plated = !pad.lands.empty() && pad.hole.has_value();
    if (pad.hole) {
        const auto& h = *pad.hole;
        if (!positive(h.drill) || !positive(h.finished) || !coordinate(h.tolerance) ||
            h.tolerance < 0 || h.tolerance >= h.finished ||
            (plated ? !positive(h.min_barrel) || h.drill < h.finished + 2 * h.min_barrel
                    : h.min_barrel != 0 || h.drill != h.finished))
            issues.push_back({id, "hole.spec"});
        if (pad.press_fit && (!plated || h.tolerance <= 0 || h.tolerance > rules.max_press_fit_tolerance ||
                              h.min_barrel < rules.min_press_fit_barrel))
            issues.push_back({id, "press_fit.contract"});
    } else if (pad.press_fit) {
        issues.push_back({id, "press_fit.contract"});
    }
    if (pad.backdrill) {
        const auto& d = *pad.backdrill;
        if (!valid(d.face) || !plated || pad.press_fit || pad.castellation_mask_pullback || !positive(d.diameter) ||
            d.diameter <= pad.hole->drill || d.stop_layer <= 0 ||
            d.stop_layer >= static_cast<int>(lib.copper_z.size()) - 1 ||
            !coordinate(d.residual_stub) || d.residual_stub < 0 || drill_depth(lib, d) <= 0)
            issues.push_back({id, "backdrill.spec"});
    }
    if (pad.castellation_mask_pullback) {
        const double pullback = *pad.castellation_mask_pullback;
        if (!plated || pad.press_fit ||
            !on_edge(lib.outline, {pad.at, pad.at}, pad.hole->drill / 2 + rules.min_collar))
            issues.push_back({id, "castellation.edge"});
        if (!positive(pullback) || pullback < rules.min_mask_pullback || !pad.mask_openings.empty())
            issues.push_back({id, "castellation.mask"});
        for (const auto tab : lib.tabs_and_cutouts)
            if (pad.hole && dist_point_segment(pad.at, tab.start, tab.end) <= pad.hole->drill / 2 + rules.min_collar)
                issues.push_back({id, "castellation.tab"});
    }
    if (!pad.hole) return;
    // The largest tool at either site defines the worst-case web.
    auto tool = [](const FabPadstack& p) {
        double diameter = p.hole->drill;
        if (p.backdrill) diameter = std::max(diameter, p.backdrill->diameter);
        for (const auto& cut : p.recesses) diameter = std::max(diameter, cut.diameter);
        return diameter;
    };
    for (const auto& [other, q] : lib.pads) {
        if (other <= id || !q.hole) continue;
        const double pitch = norm(q.at - pad.at);
        if ((pad.press_fit || q.press_fit) &&
            pitch < (tool(pad) + tool(q)) / 2 + rules.min_hole_web)
            issues.push_back({id, "press_fit.web"});
        if (pad.castellation_mask_pullback && q.castellation_mask_pullback && pitch < rules.min_pitch)
            issues.push_back({id, "castellation.pitch"});
    }
}

bool valid_paste(const FabPadstack& pad) {
    if (!pad.paste) return true;
    const auto& p = *pad.paste;
    if (pad.hole || pad.lands.size() != 1 || pad.lands.begin()->second.shape != FabPadShape::Rect ||
        !pad.paste_openings.empty() || !(p.coverage >= 0.50 && p.coverage <= 0.75) ||
        p.columns < 1 || p.rows < 1 || p.columns > 128 || p.rows > 128 || !positive(p.min_web)) return false;
    const auto [w, h] = pad.lands.begin()->second.size;
    if (p.style == FabPasteStyle::HomePlate) return p.columns == 1 && p.rows == 1 && std::min(w, h) >= 1;
    const double gap = 1 - std::sqrt(p.coverage);
    return p.style == FabPasteStyle::WindowPane &&
           (p.columns == 1 || w * gap / p.columns + kZeroGap >= p.min_web) &&
           (p.rows == 1 || h * gap / p.rows + kZeroGap >= p.min_web) && w >= p.columns && h >= p.rows;
}

Polygons apertures(const FabPaste& p, Vec2 size) {
    const auto [w, h] = size;
    if (p.style == FabPasteStyle::HomePlate) {
        // A rectangular heel and triangular toe occupy 3/4 of the bounding box.
        const double x = w * (p.toe_left ? -0.5 : 0.5), y = h * p.coverage / 1.5;
        return {{{-x, -y}, {0, -y}, {x, 0}, {0, y}, {-x, y}}};
    }
    Polygons panes;
    const double dx = w / p.columns, dy = h / p.rows, scale = std::sqrt(p.coverage);
    const double a = dx * scale / 2, b = dy * scale / 2;
    for (int row = 0; row < p.rows; ++row)
        for (int col = 0; col < p.columns; ++col) {
            const double x = (col + 0.5) * dx - w / 2, y = (row + 0.5) * dy - h / 2;
            panes.push_back({{x - a, y - b}, {x + a, y - b}, {x + a, y + b}, {x - a, y + b}});
        }
    return panes;
}

void audit_lands(const FabPadstackLibrary& lib, const std::string& id, const FabPadstack& pad, Issues& issues) {
    const auto last = static_cast<int>(lib.copper_z.size()) - 1;
    if ((!pad.hole && pad.lands.size() != 1) ||
        (pad.hole && !pad.lands.empty() && pad.lands.size() != lib.copper_z.size()))
        issues.push_back({id, "pad.layers"});
    for (const auto& [index, land] : pad.lands) {
        const bool outer = index == 0 || index == last;
        if (index < 0 || index > last || (!pad.hole && !outer) || (outer && land.remove_if_unconnected))
            issues.push_back({id, "pad.layer"});
        if (!valid_land(land)) {
            issues.push_back({id, "pad.shape"});
            continue;
        }
        if (land.thermal) {
            const auto t = *land.thermal;
            if (t.count <= 0 || t.count > 32 || !positive(t.width) || t.width > 2 * inner_radius(land) ||
                (t.angle_deg != 0 && t.angle_deg != 45 && t.angle_deg != 90))
                issues.push_back({id, "pad.thermal"});
        }
        if (pad.hole) {
            const auto collar = inner_radius(land) - pad.hole->drill / 2;
            if (collar <= 0) issues.push_back({id, "hole.annulus"});
            else if (pad.castellation_mask_pullback && collar < lib.rules.min_collar)
                issues.push_back({id, "castellation.collar"});
        }
    }
    for (const auto* openings : {&pad.mask_openings, &pad.paste_openings})
        for (const auto& [face, group] : *openings)
            if (!valid(face) || !pad.lands.contains(face == FabFace::Front ? 0 : last) || group.empty() ||
                !std::all_of(group.begin(), group.end(), simple))
                issues.push_back({id, "pad.opening"});
    if (!valid_paste(pad)) issues.push_back({id, "paste.geometry"});
}

}  // namespace

std::vector<FabPadstackIssue> FabPadstackAuditor::audit(const FabPadstackLibrary& lib) {
    Issues issues;
    const auto& r = lib.rules;
    for (double limit : {r.min_wall, r.min_recess_clearance, r.max_press_fit_tolerance, r.min_press_fit_barrel,
                         r.min_hole_web, r.min_collar, r.min_pitch, r.min_mask_pullback, r.min_edge_pullback,
                         r.min_wrap_width})
        if (!positive(limit)) return {{"library", "rules.invalid"}};
    if (!identifier(lib.name) || (lib.pads.empty() && lib.edge_plating.empty()))
        issues.push_back({"library", "library.identity"});
    const auto& z = lib.copper_z;
    if (z.size() < 2 || z.size() > 32 || z.size() % 2 != 0 || z.front() != 0 ||
        !std::all_of(z.begin() + 1, z.end(), positive) ||
        std::adjacent_find(z.begin(), z.end(), std::greater_equal<>()) != z.end())
        return {{"library", "stack.depths"}};
    if ((!lib.outline.empty() && !simple(lib.outline)) ||
        !std::all_of(lib.tabs_and_cutouts.begin(), lib.tabs_and_cutouts.end(), [](FabSegment s) { return valid(s); }))
        return {{"library", "outline.geometry"}};
    for (const auto& [id, pad] : lib.pads) {
        if (!identifier(id) || !valid(pad.at)) issues.push_back({id, "pad.identity"});
        audit_lands(lib, id, pad, issues);
        audit_hole(lib, id, pad, issues);
        audit_cuts(lib, id, pad, issues);
    }
    audit_edges(lib, issues);
    return issues;
}

namespace {

std::string mm(double um) {
    auto nm = std::llround(um * 1000);
    const auto magnitude = std::abs(nm);
    std::string s = std::to_string(magnitude / 1000000);
    if (magnitude % 1000000) {
        s += "." + std::to_string(1000000 + magnitude % 1000000).substr(1);
        while (s.back() == '0') s.pop_back();
    }
    if (nm < 0) s.insert(s.begin(), '-');
    return s;
}

std::string xy(Vec2 p) { return mm(p.x) + " " + mm(p.y); }
std::string point_json(Vec2 p) { return "[" + mm(p.x) + "," + mm(p.y) + "]"; }
std::string face_name(FabFace face) { return face == FabFace::Front ? "front" : "back"; }

std::string shape_name(FabPadShape shape) {
    switch (shape) {
    case FabPadShape::Circle: return "circle";
    case FabPadShape::Oval: return "oval";
    case FabPadShape::Rect: return "rect";
    case FabPadShape::RoundRect: return "roundrect";
    case FabPadShape::CustomPoly: return "custom";
    }
    throw std::invalid_argument("unknown shape");
}

std::string polygon_json(const FabPolygon& poly) {
    std::string data = "[";
    for (auto p : poly) {
        if (data.size() > 1) data += ",";
        data += point_json(p);
    }
    return data + "]";
}

std::string points(const FabPolygon& poly) {
    std::string s = "(pts";
    for (auto p : poly) s += " (xy " + xy(p) + ")";
    return s + ")";
}

void keepout(std::ostream& fp, const FabPolygon& poly) {
    fp << "  (zone (net 0) (net_name \"\") (layers \"*.Cu\") (hatch edge 0.5)"
          " (connect_pads (clearance 0)) (min_thickness 0.1)"
          " (keepout (tracks not_allowed) (vias not_allowed) (pads allowed)"
          " (copperpour not_allowed) (footprints allowed)) (polygon " << points(poly) << "))\n";
}

// A circumscribed polygon never lets a trace cut inside the radial clearance.
FabPolygon recess_boundary(Vec2 at, double radius) {
    FabPolygon poly;
    constexpr double step = 5.625;
    const auto r = (radius + 0.001) / 0.9987954562051724; // cos(180 / 64 degrees)
    for (int i = 0; i < 64; ++i) poly.push_back(at + rotate({r, 0}, i * step));
    return poly;
}

// Resolve the placement once. Every output uses the same physical coordinates,
// including aperture winding, the drill stop index and the thermal direction.
struct Placement {
    bool mirror;
    int last;
    Vec2 point(Vec2 p) const { return {mirror ? -p.x : p.x, p.y}; }
    FabFace face(FabFace f) const {
        return !mirror ? f : f == FabFace::Front ? FabFace::Back : FabFace::Front;
    }
    int index(int i) const { return mirror ? last - i : i; }
    std::string layer(int i) const {
        if (index(i) == 0) return "F.Cu";
        if (index(i) == last) return "B.Cu";
        return "In" + std::to_string(index(i)) + ".Cu";
    }
    FabPolygon polygon(FabPolygon poly, Vec2 origin = {}) const {
        for (auto& p : poly) p = point(p + origin);
        if (mirror) std::reverse(poly.begin(), poly.end());
        return poly;
    }
};

struct Writer {
    const FabPadstackLibrary& lib;
    Placement place;
    FabPadstackExport out;
    std::ostringstream fp, json, drills;
    std::vector<std::string> wrap_ids;

    explicit Writer(const FabPadstackLibrary& source)
        : lib(source), place{source.mirrored, static_cast<int>(source.copper_z.size()) - 1} {
        for (auto* stream : {&fp, &json, &drills}) stream->imbue(std::locale::classic());
    }

    void loss(const std::string& code) {
        if (std::find(out.cam_losses.begin(), out.cam_losses.end(), code) == out.cam_losses.end())
            out.cam_losses.push_back(code);
    }

    void operation(const std::string& id, Vec2 at, const std::string& kind, FabFace face, double diameter,
                   double depth, int angle, double tolerance, double stub, const std::string& stop) {
        const auto side = face_name(place.face(face));
        drills << id << ',' << mm(at.x) << ',' << mm(at.y) << ',' << kind << ',' << side << ','
               << mm(diameter) << ',' << mm(depth) << ',' << angle << ',' << mm(tolerance)
               << ',' << mm(stub) << ',' << stop << '\n';
        auto note = id + " " + kind + " " + side + " DIA " + mm(diameter) + " DEPTH " + mm(depth);
        if (tolerance) note += " +/- " + mm(tolerance);
        if (angle) note += " mm ANGLE " + std::to_string(angle) + " DEG";
        if (!stop.empty()) note += " STOP " + stop + " STUB " + mm(stub);
        out.callouts.push_back(angle ? note : note + " mm");
    }

    void machining(const std::string& id, const FabPadstack& pad);
    void land(const FabLand& l, int i);
    void padstack(const std::string& id, const FabPadstack& pad);
    void edges();
    void graphic(const FabPolygon& poly, const std::string& layer);
    FabPadstackExport finish();
};

void Writer::machining(const std::string& id, const FabPadstack& pad) {
    const auto at = place.point(pad.at);
    const auto h = *pad.hole;
    fp << " (drill " << mm(h.finished) << ")";
    json << ",\"hole\":{\"drill\":" << mm(h.drill) << ",\"finished\":" << mm(h.finished)
         << ",\"tolerance\":" << mm(h.tolerance) << ",\"min_barrel\":" << mm(h.min_barrel)
         << ",\"press_fit\":" << (pad.press_fit ? "true" : "false") << "}";
    loss("footprint.finished_tolerance_and_plating");
    out.callouts.push_back(id + (pad.press_fit ? " PRESS-FIT" : pad.lands.empty() ? " NPTH" : " PTH") +
                           " DRILL " + mm(h.drill) + " FINISHED " + mm(h.finished) + " +/- " +
                           mm(h.tolerance) + " MIN BARREL " + mm(h.min_barrel) + " mm");
    if (pad.press_fit) fp << " (property pad_prop_pressfit)";
    if (pad.castellation_mask_pullback) {
        const auto amount = mm(*pad.castellation_mask_pullback);
        fp << " (property pad_prop_castellated) (solder_mask_margin " << amount << ")";
        json << ",\"castellation_mask_pullback\":" << amount;
        out.callouts.push_back(id + " CASTELLATED HALF-HOLE MASK PULLBACK " + amount + " mm");
        loss("footprint.board_outline_and_tab_context");
    }
    if (pad.backdrill) {
        const auto d = *pad.backdrill;
        const auto stop = place.layer(d.stop_layer);
        const auto start = place.face(d.face) == FabFace::Front ? "F.Cu" : "B.Cu";
        fp << " (backdrill (size " << mm(d.diameter) << ") (layers \"" << start << "\" \"" << stop << "\"))";
        const double depth = drill_depth(lib, d);
        operation(id, at, "BACKDRILL", d.face, d.diameter, depth, 0, 0, d.residual_stub, stop);
        json << ",\"backdrill\":{\"from\":\"" << start << "\",\"stop\":\"" << stop
             << "\",\"diameter\":" << mm(d.diameter) << ",\"depth\":" << mm(depth)
             << ",\"stub\":" << mm(d.residual_stub) << "}";
        loss("footprint.backdrill_stub_and_depth");
    }
    json << ",\"recesses\":[";
    bool first = true;
    for (const auto& cut : pad.recesses) {
        const auto side = face_name(place.face(cut.face));
        const bool cone = cut.kind == FabCut::Countersink;
        const auto kind = cone ? "CSK" : cut.kind == FabCut::Counterbore ? "CBORE" : "BACKSPOTFACE";
        operation(id, at, kind, cut.face, cut.diameter, cut.depth, cut.angle_deg, cut.tolerance, 0, "");
        fp << " (" << side << "_post_machining " << (cone ? "countersink" : "counterbore")
           << " (size " << mm(cut.diameter) << ")";
        if (cone) fp << " (angle " << cut.angle_deg << ")";
        else fp << " (depth " << mm(cut.depth) << ")";
        fp << ")";
        if (!first) json << ",";
        first = false;
        json << "{\"kind\":\"" << kind << "\",\"face\":\"" << side << "\",\"diameter\":" << mm(cut.diameter)
             << ",\"depth\":" << mm(cut.depth) << ",\"angle_deg\":" << cut.angle_deg
             << ",\"tolerance\":" << mm(cut.tolerance) << ",\"copper_keepout\":" << mm(cut.copper_keepout) << "}";
        out.callouts.push_back(id + " " + side + " RADIAL COPPER KEEPOUT " + mm(cut.copper_keepout) +
                               " mm BEYOND RECESS");
        loss("footprint.recess_tolerance_and_pad_clearance");
        if (cut.kind == FabCut::Backspotface) loss("footprint.backspotface_as_counterbore");
    }
    json << "]";
}

void Writer::land(const FabLand& l, int i) {
    const auto name = shape_name(l.shape);
    const auto gap = mm(l.antipad_clearance);
    fp << " (size " << xy(l.size) << ") (clearance " << gap << ")";
    json << "{\"layer\":\"" << place.layer(i) << "\",\"shape\":\"" << (name == "custom" ? "custom_poly" : name)
         << "\",\"size\":" << point_json(l.size) << ",\"antipad_clearance\":" << gap
         << ",\"remove_if_unconnected\":" << (l.remove_if_unconnected ? "true" : "false");
    if (l.shape == FabPadShape::RoundRect) {
        fp << " (roundrect_rratio " << mm(1000 * l.corner_radius / std::min(l.size.x, l.size.y)) << ")";
        json << ",\"corner_radius\":" << mm(l.corner_radius);
    }
    if (l.shape == FabPadShape::CustomPoly) {
        const auto poly = place.polygon(l.polygon);
        fp << " (options (clearance outline) (anchor circle)) (primitives (gr_poly "
           << points(poly) << " (width 0) (fill yes)))";
        json << ",\"polygon\":" << polygon_json(poly);
    }
    if (l.thermal) {
        const auto t = *l.thermal;
        const int angle = place.mirror ? 180 - t.angle_deg : t.angle_deg;
        fp << " (zone_connect 1) (thermal_gap " << gap << ") (thermal_bridge_width " << mm(t.width)
           << ") (thermal_bridge_angle " << angle << ")";
        json << ",\"thermal\":{\"count\":" << t.count << ",\"width\":" << mm(t.width)
             << ",\"angle_deg\":" << angle << "}";
        loss("footprint.thermal_count_and_angle_roundtrip");
    }
    json << "}";
}

void Writer::graphic(const FabPolygon& poly, const std::string& layer) {
    fp << "  (fp_poly " << points(poly) << " (stroke (width 0) (type solid)) (fill yes) (layer \""
       << layer << "\")";
    if (layer == "F.Cu" || layer == "B.Cu") {
        // Footprint-local IDs. The board editor remaps these on placement.
        const auto ordinal = std::to_string(1000000000000ULL + wrap_ids.size()).substr(1);
        wrap_ids.push_back("4b522d65-6467-4000-8000-" + ordinal);
        fp << " (uuid \"" << wrap_ids.back() << "\")";
    }
    fp << ")\n";
}

void Writer::padstack(const std::string& id, const FabPadstack& pad) {
    const auto at = place.point(pad.at);
    const bool mechanical = pad.lands.empty();
    const int primary = pad.hole ? place.index(0) : pad.lands.begin()->first;
    const auto side = primary == 0 ? FabFace::Front : FabFace::Back;
    const auto prefix = place.face(side) == FabFace::Front ? "F." : "B.";
    const auto type = mechanical ? "np_thru_hole" : pad.hole ? "thru_hole" : "smd";
    fp << "  (pad \"" << (mechanical ? "" : id) << "\" " << type << " "
       << (mechanical ? "circle" : shape_name(pad.lands.at(primary).shape)) << " (at " << xy(at) << ")";
    json << "{\"id\":\"" << id << "\",\"at\":" << point_json(at);
    if (pad.hole) machining(id, pad);
    fp << " (layers ";
    if (pad.hole) fp << "\"*.Cu\"";
    else fp << "\"" << prefix << "Cu\"";
    for (auto face : {FabFace::Front, FabFace::Back})
        if ((pad.hole || side == face) && !pad.mask_openings.contains(face))
            fp << (place.face(face) == FabFace::Front ? " \"F.Mask\"" : " \"B.Mask\"");
    fp << ")";
    json << ",\"lands\":[";
    if (mechanical) {
        fp << " (size " << mm(pad.hole->finished) << " " << mm(pad.hole->finished) << ")";
    } else {
        land(pad.lands.at(primary), primary);
        if (pad.hole) {
            const int removed = static_cast<int>(std::count_if(pad.lands.begin(), pad.lands.end(),
                [](const auto& entry) { return entry.second.remove_if_unconnected; }));
            if (removed && removed == place.last - 1) fp << " (remove_unused_layers yes) (keep_end_layers yes)";
            else if (removed) loss("footprint.selective_nfp");
            fp << " (padstack (mode custom)";
            for (int n = 1; n <= place.last; ++n) {
                const auto i = place.index(n);
                const auto& l = pad.lands.at(i);
                fp << " (layer \"" << place.layer(i) << "\" (shape " << shape_name(l.shape) << ")";
                json << ",";
                land(l, i);
                fp << ")";
            }
            fp << ")";
        }
    }
    fp << ")\n";
    for (const auto& cut : pad.recesses) keepout(fp, recess_boundary(at, cut.diameter / 2 + cut.copper_keepout));
    json << "],\"openings\":[";
    bool first = true;
    auto openings = [&](FabFace face, const std::string& material, const Polygons& polys) {
        const auto layer = (place.face(face) == FabFace::Front ? "F." : "B.") + material;
        for (const auto& p : polys) {
            const auto poly = place.polygon(p, pad.at);
            graphic(poly, layer);
            if (!first) json << ",";
            first = false;
            json << "{\"layer\":\"" << layer << "\",\"polygon\":" << polygon_json(poly) << "}";
        }
    };
    for (const auto& [face, polys] : pad.mask_openings) openings(face, "Mask", polys);
    for (const auto& [face, polys] : pad.paste_openings) openings(face, "Paste", polys);
    if (pad.paste) {
        const auto& p = *pad.paste;
        openings(side, "Paste", apertures(p, pad.lands.at(primary).size));
        const auto style = p.style == FabPasteStyle::HomePlate ? "HOME-PLATE" : "WINDOW-PANE";
        out.callouts.push_back(id + " " + style + " " + std::to_string(p.columns) + "x" +
                               std::to_string(p.rows) + " COVERAGE " + mm(p.coverage * 100000) + "%");
        json << "],\"paste\":{\"style\":\"" << style << "\",\"columns\":" << p.columns << ",\"rows\":" << p.rows
             << ",\"coverage\":" << mm(p.coverage * 1000) << ",\"min_web\":" << mm(p.min_web) << "}";
    } else json << "]";
    json << "}";
}

void Writer::edges() {
    json << "],\"edge_plating\":[";
    bool first = true;
    for (const auto& edge : lib.edge_plating) {
        if (!first) json << ",";
        first = false;
        const auto a = place.point(edge.span.start), b = place.point(edge.span.end);
        json << "{\"start\":" << point_json(a) << ",\"end\":" << point_json(b) << ",\"wrap\":[";
        out.callouts.push_back("EDGE PLATE " + xy(a) + " TO " + xy(b) + " mm CONTINUOUS BOTH FACES");
        bool first_strip = true;
        for (auto face : {FabFace::Front, FabFace::Back}) {
            const auto layer = place.face(face) == FabFace::Front ? "F.Cu" : "B.Cu";
            for (auto strip : face == FabFace::Front ? edge.front : edge.back) {
                const auto poly = place.polygon(strip_polygon(lib.outline, edge.span, strip));
                graphic(poly, layer);
                if (!first_strip) json << ",";
                first_strip = false;
                json << "{\"layer\":\"" << layer << "\",\"polygon\":" << polygon_json(poly) << "}";
            }
        }
        json << "]}";
        loss("footprint.edge_metallization");
    }
    if (!wrap_ids.empty()) {
        fp << "  (group \"KR_EdgePlating\" (members";
        for (const auto& id : wrap_ids) fp << " \"" << id << "\"";
        fp << "))\n";
        // An exact touch violates a zero minimum in the board editor. Allow
        // one database unit only for this group's contact with the outline.
        out.edge_clearance_rule =
            R"rule((rule "Plated edge contact"
  (condition "(A.memberOfGroup('KR_EdgePlating') && B.Layer == 'Edge.Cuts') || (B.memberOfGroup('KR_EdgePlating') && A.Layer == 'Edge.Cuts')")
  (constraint edge_clearance (min -0.000001mm)))
)rule";
    }
    json << "],\"edge_keepouts\":[";
    first = true;
    for (auto tab : lib.tabs_and_cutouts) {
        const auto d = tab.end - tab.start;
        const auto along = d * (lib.rules.min_edge_pullback / norm(d));
        const Vec2 normal{-along.y, along.x};
        const auto a = tab.start - along, b = tab.end + along;
        const auto poly = place.polygon({a + normal, b + normal, b - normal, a - normal});
        keepout(fp, poly);
        if (!first) json << ",";
        first = false;
        json << polygon_json(poly);
    }
    json << "]";
}

FabPadstackExport Writer::finish() {
    fp << "(footprint \"" << lib.name << "\" (version 20260206) (generator \"hyperroute\") (layer \""
       << place.layer(0) << "\")\n";
    drills << "pad,x_mm,y_mm,operation,face,diameter_mm,depth_mm,angle_deg,depth_tolerance_mm,stub_mm,stop_layer\n";
    json << "{\"schema\":1,\"name\":\"" << lib.name << "\",\"units\":\"mm\",\"copper_z\":[";
    for (int i = 0; i <= place.last; ++i) {
        if (i) json << ",";
        json << mm(place.mirror ? lib.copper_z.back() - lib.copper_z[place.index(i)] : lib.copper_z[i]);
    }
    json << "],\"outline\":" << polygon_json(place.polygon(lib.outline)) << ",\"pads\":[";
    for (const auto& [id, pad] : lib.pads) {
        if (id != lib.pads.begin()->first) json << ",";
        padstack(id, pad);
    }
    edges();
    loss("ipc2581.attributes_require_manifest");
    loss("gerber_x2.attributes_require_manifest");
    auto strings = [&](const char* key, const std::vector<std::string>& values) {
        json << ",\"" << key << "\":[";
        bool first = true;
        for (const auto& s : values) {
            if (!first) json << ",";
            first = false;
            json << "\"" << s << "\"";
        }
        json << "]";
    };
    strings("callouts", out.callouts);
    strings("cam_losses", out.cam_losses);
    // Identifiers are limited to ASCII file-safe characters. Generated notes
    // contain no XML metacharacters or Gerber field/command separators.
    auto attribute = [&](const std::string& key, const std::string& value) {
        out.ipc2581_attributes += "<NonstandardAttribute name=\"" + key + "\" type=\"STRING\" value=\"" + value + "\"/>\n";
        out.gerber_x2_attributes += "%TF" + key + "," + value + "*%\n";
    };
    attribute("KRManifest", lib.name + ".json REQUIRED");
    for (std::size_t i = 0; i < out.callouts.size(); ++i)
        attribute("KRNote" + std::to_string(i + 1), out.callouts[i]);
    out.footprint = fp.str() + ")\n";
    out.manifest_json = json.str() + "}\n";
    out.secondary_drills_csv = drills.str();
    return std::move(out);
}

}  // namespace

FabPadstackExport FabPadstackEmitter::emit(const FabPadstackLibrary& lib) {
    const auto issues = FabPadstackAuditor::audit(lib);
    if (!issues.empty()) throw std::invalid_argument(issues.front().subject + ": " + issues.front().code);
    return Writer(lib).finish();
}

}  // namespace kr
