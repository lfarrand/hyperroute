// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/stencil_tooling.hpp"

#include "aperture_check.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

using std::numbers::pi;
using Pattern = StencilPattern;
using Generator = StencilToolingGenerator;
using detail::plot_json_string;
constexpr auto top = StencilFace::Top;
constexpr auto bottom = StencilFace::Bottom;

void require(bool valid, const char* reason) {
    if (!valid) throw std::invalid_argument(reason);
}

bool length(double n) { return n > 0 && n < 1e7; }

StencilRelease release(double area, double perimeter, double width, double foil) {
    require(foil >= 0.001 && length(foil) && length(width) && std::isfinite(area) && area > 0 && perimeter > 0,
            "Invalid aperture or foil");
    return {area, perimeter, width, area / (perimeter * foil), width / foil};
}

// Minimum caliper width includes supporting lines across a concave notch.
double caliper(std::vector<Vec2> points) {
    std::sort(points.begin(), points.end(), [](Vec2 a, Vec2 b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    });
    std::vector<Vec2> hull;
    for (int pass = 0; pass < 2; ++pass) {
        const auto start = hull.size();
        for (auto p : points) {
            while (hull.size() >= start + 2) {
                const auto a = hull[hull.size() - 2];
                if (cross(hull.back() - a, p - a) > 0) break;
                hull.pop_back();
            }
            hull.push_back(p);
        }
        hull.pop_back();
        std::reverse(points.begin(), points.end());
    }
    double width = 1e7;
    for (std::size_t i = 0; i < hull.size(); ++i) {
        const auto a = hull[i], edge = hull[(i + 1) % hull.size()] - a;
        double span = 0;
        for (auto p : hull) span = std::max(span, cross(edge, p - a));
        width = std::min(width, span / norm(edge));
    }
    return width;
}

} // namespace

StencilRelease Generator::rounded_rect(Vec2 size, double radius, double foil) {
    const double width = std::min(size.x, size.y);
    require(length(size.x) && length(size.y) && radius >= 0 && radius <= width / 2, "Invalid rounded rectangle");
    return release(size.x * size.y - (4 - pi) * radius * radius,
                   2 * (size.x + size.y) - 2 * (4 - pi) * radius, width, foil);
}

StencilRelease Generator::polygon(const std::vector<Vec2>& v, double foil) {
    const auto n = v.size();
    require(n >= 3 && n <= 4096, "Invalid polygon vertex count");
    double twice_area = 0, perimeter = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = v[i], b = v[(i + 1) % n];
        require(length(norm(b - a)), "Invalid polygon edge");
        for (std::size_t j = i + 2; j < n; ++j) {
            if (!i && j == n - 1) continue;
            require(!segments_intersect(a, b, v[j], v[(j + 1) % n]), "Self-intersecting polygon");
        }
        twice_area += cross(a - v.front(), b - v.front());
        perimeter += norm(b - a);
    }
    return release(std::abs(twice_area) / 2, perimeter, caliper(v), foil);
}

namespace {

struct Cut {
    Shape image;
    StencilRelease nominal;
};

Cut box_cut(Transform frame, Vec2 size, double r, double foil) {
    const auto metrics = Generator::rounded_rect(size, r, foil);
    const auto [x, y] = size * 0.5;
    if (r == x && r == y) return {Shape::circle(frame.offset, r), metrics};
    if (!r) return {frame.apply(Shape::rect(-x, -y, x, y)), metrics};

    // Bound the deviation of a laser path from the analytical corner to 0.02 um.
    const int steps = arc_chord_count(r, pi / 2, 0.02, 4);
    std::vector<Vec2> points;
    for (int i = 0; i < 4; ++i) {
        const Vec2 c{(i == 0 || i == 3) ? x - r : r - x, i < 2 ? y - r : r - y};
        for (int j = 0; j <= steps; ++j) {
            const Vec2 p = frame.apply(c + rotate({r, 0}, 90.0 * (i + double(j) / steps)));
            if (points.empty() || (norm(p - points.back()) > kZeroGap && norm(p - points.front()) > kZeroGap))
                points.push_back(p);
        }
    }
    return {Shape::polygon(std::move(points)), metrics};
}

Cut poly_cut(Transform frame, const std::vector<Vec2>& points, double foil) {
    return {frame.apply(Shape::polygon(points)), Generator::polygon(points, foil)};
}

bool on_face(const KiCadSExpr& node, StencilFace face) {
    const auto* layers = node.find("layers");
    if (!layers) layers = node.find("layer");
    if (!layers) return false;
    return std::any_of(layers->items.begin(), layers->items.end(), [&](const auto& layer) {
        return layer.atom == "*.Paste" || layer.atom == (face == top ? "F.Paste" : "B.Paste");
    });
}

double field(const KiCadSExpr& node, const char* name, double fallback = 0) {
    const auto* item = node.find(name);
    return item ? item->number_at(1) : fallback;
}

struct Land {
    StencilPad id;
    StencilRule rule;
    Transform frame;
    Vec2 size;
    double radius, foil;
    Cut source;
    std::size_t first = 0, count = 0;
    double area = 0;
};

Cut source_cut(const KiCadPad& pad, const KiCadSExpr& node, Land& land, Vec2 margin) {
    const auto& shape = pad.pad_shape;
    require(length(pad.size_um.x) && length(pad.size_um.y) && std::isfinite(pad.rotation_deg),
            "Invalid pad dimensions or rotation");
    require(!node.find("chamfer") && !node.find("padstack"), "Unsupported pad stack or chamfer");
    land.size = pad.size_um + margin * 2;
    const auto half = land.size * 0.5;
    const double limit = std::min(half.x, half.y);
    require(length(limit), "Closed paste aperture");
    if (shape == "custom") {
        const auto* primitives = node.find("primitives");
        require(primitives && primitives->size() == 2 && primitives->find("gr_poly") &&
                !margin.x && !margin.y && land.rule.pattern == Pattern::Original, "Unsupported custom aperture");
        const auto& poly = *primitives->find("gr_poly");
        const auto* pts = poly.find("pts");
        require(pts && field(poly, "width") == 0 && poly.find("fill") && poly.find("fill")->atom_at(1) == "yes",
                "Expected a filled polygon without stroke");
        std::vector<Vec2> v;
        for (const auto* p : pts->find_all("xy")) v.push_back({1000 * p->number_at(1), 1000 * p->number_at(2)});
        require(pts->size() == v.size() + 1, "Unsupported polygon segment");
        if (v.size() > 1 && norm(v.back() - v.front()) < kZeroGap) v.pop_back();
        auto cut = poly_cut(land.frame, v, land.foil);
        // The entire anchor must already be inside this single solid.
        require(point_in_polygon({}, v) && dist_point_polyline_closed({}, v) >= norm(half) - kZeroGap,
                "Polygon does not enclose pad anchor");
        return cut;
    }
    if (shape == "circle" || shape == "oval") {
        require(shape != "circle" || half.x == half.y, "Unequal circle diameters");
        land.radius = limit;
    } else {
        require(shape == "rect" || shape == "roundrect", "Unsupported aperture shape");
        const double ratio = shape == "rect" ? 0 : pad.roundrect_rratio.value_or(0.25);
        require(ratio >= 0 && ratio <= 0.5, "Invalid corner ratio");
        land.radius = std::clamp(shape == "rect" || margin.x == margin.y
            ? std::min(pad.size_um.x, pad.size_um.y) * ratio + margin.x : 2 * limit * ratio, 0.0, limit);
    }
    return box_cut(land.frame, land.size, land.radius, land.foil);
}

double min_ratio(const StencilProcess& p) { return p.nano_coated ? 0.60 : 0.66; }

double powder_width(const StencilProcess& p) {
    // Five particles across, using the upper nominal sieve size in um.
    switch (p.powder) {
    case StencilPowder::Type3: return 5 * 45;
    case StencilPowder::Type4: return 5 * 38;
    case StencilPowder::Type5: return 5 * 25;
    }
    throw std::invalid_argument("Unknown powder type");
}

bool via_clear(const KiCadPcb& board, StencilFace face, const Shape& image, double gap) {
    const auto* layer = face == top ? "F.Cu" : "B.Cu";
    for (const auto& via : board.vias) {
        if (via.via_type != "through" && via.start_layer != layer && via.end_layer != layer) continue;
        require(length(via.drill_um), "Unknown via drill");
        if (dist_point_shape(via.position_um, image) + kZeroGap < via.drill_um / 2 + gap) return false;
    }
    return true;
}

std::vector<Cut> panes(const KiCadPcb& board, const StencilProcess& p, const Land& l) {
    const auto& r = l.rule;
    require(r.rows >= 1 && r.columns >= 1 && r.rows <= 64 && r.columns <= 64 &&
            r.rows * r.columns > 1 && r.target_coverage >= 0.55 && r.target_coverage <= 0.70 &&
            r.pane_web_um >= 250 && length(r.pullback_um), "Invalid window-pane rules");
    const double web = std::max({r.pane_web_um, p.min_web_um, r.min_web_um});
    const auto cell = [&](double d, int count) { return (d - 2 * r.pullback_um - (count - 1) * web) / count; };
    const Vec2 size{cell(l.size.x, r.columns), cell(l.size.y, r.rows)};
    require(length(size.x) && length(size.y), "Infeasible window web");
    std::vector<Transform> cells;
    for (int j = 0; j < r.rows; ++j) {
        for (int i = 0; i < r.columns; ++i) {
            Vec2 offset{(i - (r.columns - 1) * 0.5) * (size.x + web),
                        (j - (r.rows - 1) * 0.5) * (size.y + web)};
            cells.push_back({l.frame.apply(offset), l.frame.rot_deg});
        }
    }
    // Equal-area panes. Discard cells that would print into a drill, then
    // redistribute the target over the survivors without shrinking the webs.
    // Leave room for nanometre coordinate rounding at a coverage boundary.
    const double low = std::max(0.55, r.min_coverage), high = std::min(0.70, r.max_coverage);
    require(r.target_coverage >= low && r.target_coverage <= high, "Target outside coverage limits");
    const double guard = std::min(0.00002, (high - low) / 2);
    const double target = std::max(low + guard, std::min(r.target_coverage, high - guard));
    while (!cells.empty()) {
        const double scale = std::sqrt(l.source.nominal.area_um2 * target /
                                       (double(cells.size()) * size.x * size.y));
        require(scale <= 1 + 1e-12, "Infeasible window coverage");
        std::vector<Cut> result;
        std::vector<Transform> clear;
        for (auto cell_frame : cells) {
            auto cut = box_cut(cell_frame, size * scale, 0, l.foil);
            if (!via_clear(board, l.id.face, cut.image, p.via_clearance_um)) continue;
            for (auto corner : cut.image.pts)
                require(dist_point_shape(corner, l.source.image) < kZeroGap, "Window outside source pad");
            clear.push_back(cell_frame);
            result.push_back(std::move(cut));
        }
        if (clear.size() == cells.size()) return result;
        cells = std::move(clear);
    }
    throw std::invalid_argument("All panes blocked by vias");
}

Cut passive(const KiCadFootprint& fp, const Land& l) {
    require(fp.pads.size() == 2, "Expected a two-terminal passive");
    auto frame = l.frame;
    auto size = l.size;
    const auto delta = fp.pads[1 - l.id.pad].position_um - frame.offset;
    const auto local = rotate(delta, -frame.rot_deg);
    require(norm(local) > kZeroGap, "Missing passive axis");
    if (std::abs(local.y) > std::abs(local.x)) {
        std::swap(size.x, size.y);
        frame.rot_deg += local.y > 0 ? 90 : -90;
    } else if (local.x < 0) frame.rot_deg += 180;
    const auto [x, y] = size * 0.5;
    const double d = l.rule.pullback_um;
    require(d > 0 && d < x, "Invalid passive pullback");
    std::vector<Vec2> v;
    if (l.rule.pattern == Pattern::HomePlate) {
        v = {{-x, -y}, {x - d, -y}, {x - d / 2, 0}, {x - d, y}, {-x, y}};
    } else if (l.rule.pattern == Pattern::InvertedHomePlate) {
        v = {{-x, -y}, {x - d, -y}, {x - 2 * d, 0}, {x - d, y}, {-x, y}};
    } else {
        v = {{-x, -y}, {x - d, -y}, {x - d, -y / 2}, {x - 2 * d, -y / 2},
             {x - 2 * d, y / 2}, {x - d, y / 2}, {x - d, y}, {-x, y}};
    }
    return poly_cut(frame, v, l.foil);
}

std::vector<Cut> compensate(const KiCadPcb& board, const StencilProcess& p, const Land& l) {
    const auto& fp = board.footprints[l.id.footprint];
    const auto& pad = fp.pads[l.id.pad];
    const auto& r = l.rule;
    switch (r.pattern) {
    case Pattern::Original: return {l.source};
    case Pattern::HomePlate:
    case Pattern::InvertedHomePlate:
    case Pattern::UNotch: return {passive(fp, l)};
    case Pattern::WindowPane: return panes(board, p, l);
    case Pattern::FineLead:
    case Pattern::Ball: {
        const bool ball = r.pattern == Pattern::Ball;
        require(r.reduction >= 0.10 && r.reduction <= 0.15 && r.corner_um >= 50 &&
                (!ball || pad.pad_shape == "circle"), "Invalid fine-pitch rule");
        auto reduced = [&](double fraction) {
            auto size = l.size;
            if (ball || l.size.x <= l.size.y) size.x *= 1 - fraction;
            if (ball || l.size.y < l.size.x) size.y *= 1 - fraction;
            const double radius = ball ? size.x / 2 : r.corner_um;
            require(radius >= 50, "Ball radius too small");
            return box_cut(l.frame, size, radius, l.foil);
        };
        auto cut = reduced(r.reduction);
        if (cut.nominal.area_ratio < min_ratio(p) && r.reduction > 0.10) cut = reduced(0.10);
        return {std::move(cut)};
    }
    case Pattern::Anchor: {
        const double d = r.overprint_um;
        require(length(d), "Invalid overprint");
        return {box_cut(l.frame, l.size + Vec2{2 * d, 2 * d}, l.radius + d, l.foil)};
    }
    case Pattern::PinInPaste: {
        const double h = board.stackup.board_thickness_um.value_or(0);
        const double drill = pad.drill_um, pin = r.pin_diameter_um;
        require(pad.pad_type == "thru_hole" && !pad.drill_is_oval && !norm(pad.drill_offset_um) &&
                length(h) && length(pin) && length(drill) && pin < drill && r.barrel_fill > 0 &&
                r.barrel_fill <= 1 && r.metal_volume_fraction > 0 && r.metal_volume_fraction <= 1,
                "Missing or invalid pin-in-paste process data");
        const double d = std::sqrt((drill * drill - pin * pin) * h * r.barrel_fill /
                                   (r.metal_volume_fraction * l.foil));
        require(d >= drill, "Pin aperture smaller than drill");
        return {box_cut(l.frame, {d, d}, d / 2, l.foil)};
    }
    }
    throw std::invalid_argument("Unknown compensation pattern");
}

void check_steps(const StencilProcess& p, StencilFace face, const Shape& s) {
    for (const auto& pocket : p.pockets) {
        if (pocket.face != face) continue;
        const auto [x0, y0, x1, y1] = pocket.bounds_um;
        const Vec2 v[]{{x0,y0}, {x1,y0}, {x1,y1}, {x0,y1}};
        for (int i = 0; i < 4; ++i)
            require(dist_segment_shape(v[i], v[(i + 1) % 4], s) + kZeroGap >= p.step_clearance_um,
                    "Step-edge clearance");
    }
}

void validate(const StencilProcess& p) {
    require(p.evidence.find_first_not_of(" \t\r\n") != std::string::npos, "Missing process evidence");
    require(length(p.foil_um) && p.min_web_um >= 0.001 && length(p.min_web_um) && length(p.min_aspect) &&
            p.step_clearance_um >= 3000 && length(p.step_clearance_um) && length(p.via_clearance_um),
            "Invalid stencil process");
    (void)powder_width(p);
    for (const auto& pocket : p.pockets) {
        const auto& b = pocket.bounds_um;
        require((pocket.face == top || pocket.face == bottom) && length(b.x1 - b.x0) &&
                length(b.y1 - b.y0) && length(pocket.foil_um), "Invalid foil pocket");
        for (const auto& other : p.pockets) {
            if (&other == &pocket) break;
            const auto& a = other.bounds_um;
            require(pocket.face != other.face || a.x1 < b.x0 || a.y1 < b.y0 || b.x1 < a.x0 || b.y1 < a.y0,
                    "Overlapping foil pockets");
        }
    }
}

void check_graphics(const KiCadSExpr& parent) {
    for (const auto& node : parent.items)
        if (node.is_list && node.head() != "pad" && node.head() != "footprint" && node.head() != "module")
            require(!on_face(node, top) && !on_face(node, bottom), "Non-pad paste artwork");
}

// The native copper helper only bounds standard pads. In particular the
// size of a custom pad is its anchor, which may be far smaller than its copper.
Shape guard_shape(const KiCadPad& pad) {
    require(pad.pad_shape == "rect" || pad.pad_shape == "roundrect" ||
            pad.pad_shape == "circle" || pad.pad_shape == "oval", "Unsupported neighbouring copper shape");
    return pad.copper_shape_world();
}

void collect(const KiCadPcb& board, const StencilProcess& p, std::vector<Land>& lands, StencilTooling& out) {
    check_graphics(board.root);
    const auto* setup = board.root.find("setup");
    const double global = setup ? field(*setup, "pad_to_paste_clearance") : 0;
    const double ratio = setup ? field(*setup, "pad_to_paste_clearance_ratio") : 0;
    std::size_t used = 0;
    for (std::size_t f = 0; f < board.footprints.size(); ++f) {
        const auto& fp = board.footprints[f];
        require(fp.top_level_index < board.root.items.size(), "Missing native footprint");
        const auto& footprint = board.root.items[fp.top_level_index];
        require(footprint.head() == "footprint" || footprint.head() == "module", "Missing native footprint");
        check_graphics(footprint);
        const auto nodes = footprint.find_all("pad");
        require(nodes.size() == fp.pads.size(), "Incomplete pad records");
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& pad = fp.pads[i];
            const auto& node = *nodes[i];
            require(pad.has_layer_list && node.find("at"), "Missing pad layers or position");
            const auto lib = p.library.find({fp.library_id, pad.pad_number});
            for (auto face : {top, bottom}) {
                Land l{};
                l.id = {f, i, face};
                const auto it = p.exceptions.find(l.id);
                const bool pin = it != p.exceptions.end() && it->second.pattern == Pattern::PinInPaste;
                // Even unprinted lands must clear a step. A copper bounding
                // rectangle is conservative for a rounded rectangular pad.
                if (!p.pockets.empty() && pad.on_layer(face == top ? "F.Cu" : "B.Cu"))
                    check_steps(p, face, guard_shape(pad));
                if (!on_face(node, face) && !pin) continue;
                if (lib != p.library.end()) l.rule = lib->second;
                if (it != p.exceptions.end()) {
                    ++used;
                    l.rule = it->second;
                }
                require(l.rule.min_web_um == 0 || length(l.rule.min_web_um), "Invalid local web");
                require(!l.rule.package.empty() && l.rule.min_coverage >= 0 &&
                        l.rule.max_coverage >= l.rule.min_coverage && std::isfinite(l.rule.max_coverage),
                        "Invalid package coverage limits");
                l.frame = {pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg), -pad.rotation_deg};
                l.foil = p.foil_um;
                for (const auto& pocket : p.pockets)
                    if (pocket.face == face && pocket.bounds_um.contains(l.frame.offset)) l.foil = pocket.foil_um;
                Vec2 margin{};
                if (!pad.copper_layers.empty()) {
                    const double m = 1000 * field(node, "solder_paste_margin", field(footprint, "solder_paste_margin", global));
                    const double rel = field(node, "solder_paste_margin_ratio", field(footprint, "solder_paste_ratio", ratio));
                    margin = Vec2{m,m} + pad.size_um * rel;
                }
                l.source = source_cut(pad, node, l, margin);
                check_steps(p, face, l.source.image);
                l.first = out.openings.size();
                for (auto& cut : compensate(board, p, l))
                    out.openings.push_back({l.id, l.foil, std::max(l.rule.min_web_um, p.min_web_um),
                                            cut.nominal, {}, std::move(cut.image)});
                l.count = out.openings.size() - l.first;
                lands.push_back(std::move(l));
            }
        }
    }
    require(used == p.exceptions.size(), "Unmatched pad exception");
    require(!lands.empty(), "No paste pads");
}

long long nm(double um) {
    require(std::abs(um) < 1e7, "Gerber coordinate out of range");
    return std::llround(1000 * um);
}

std::string plot(const std::vector<StencilOpening>& openings, StencilFace face) {
    std::ostringstream g;
    g.imbue(std::locale::classic());
    g << "%TF.FileFunction,Paste," << (face == top ? "Top" : "Bot")
      << "*%\n%TF.FilePolarity,Positive*%\n%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\n";
    std::map<long long, int> tools;
    tools[1000] = 10;
    for (const auto& o : openings)
        if (o.source.face == face && o.image.kind == Shape::Kind::Circle)
            tools.try_emplace(nm(2 * o.image.r), 10 + static_cast<int>(tools.size()));
    for (auto [diameter, tool] : tools)
        g << "%ADD" << tool << "C," << std::fixed << std::setprecision(6) << double(diameter) / 1e6 << "*%\n";
    g << "D10*\nG01*\n";
    auto point = [&](Vec2 v, const char* operation) {
        g << 'X' << nm(v.x) << 'Y' << -nm(v.y) << operation << "*\n";
    };
    for (const auto& o : openings) {
        if (o.source.face != face) continue;
        const auto& s = o.image;
        if (s.kind == Shape::Kind::Circle) {
            g << "D" << tools.at(nm(2 * s.r)) << "*\n";
            point(s.a, "D03");
        } else {
            g << "G36*\n";
            point(s.pts.front(), "D02");
            for (std::size_t i = 1; i <= s.pts.size(); ++i) point(s.pts[i % s.pts.size()], "D01");
            g << "G37*\n";
        }
    }
    g << "M02*\n";
    return g.str();
}

// One flash or region per opening, in source order. Confirm the actual contour
// after coordinate rounding, allowing the reader to reverse its winding.
void reimport(std::vector<StencilOpening>& openings, StencilFace face, const std::string& gerber) {
    InputBudget budget;
    const auto layer = parse_gerber_layer(gerber, face == top ? "F.gtp" : "B.gbp", budget);
    require(layer.role == GerberFileRole::Paste && !layer.file_polarity_negative &&
            layer.file_attributes.at(".FileFunction") == (face == top ? "Paste,Top" : "Paste,Bot") &&
            layer.warnings.empty(), "Unexpected Gerber attributes");
    std::size_t index = 0;
    for (auto& o : openings) {
        if (o.source.face != face) continue;
        require(index < layer.ops.size(), "Missing plotted opening");
        const auto& op = layer.ops[index++];
        auto s = op.shape;
        require(op.polarity == GerberPolarity::Dark && s.kind == o.image.kind, "Unexpected plotted shape");
        if (op.is_flash) {
            s.a.y = -s.a.y;
            require(norm(s.a - o.image.a) <= 0.001 && std::abs(s.r - o.image.r) <= 0.001,
                    "Circle changed on reimport");
            o.plotted = Generator::rounded_rect({2 * s.r, 2 * s.r}, s.r, o.foil_um);
        } else {
            for (auto& v : s.pts) v.y = -v.y;
            const auto& expected = o.image.pts;
            const auto n = expected.size();
            require(op.is_region && s.pts.size() == n, "Contour changed on reimport");
            auto matches = [&](std::size_t start, std::size_t step) {
                for (std::size_t i = 0; i < n; ++i)
                    if (norm(s.pts[(start + step * i) % n] - expected[i]) > 0.001) return false;
                return true;
            };
            bool found = false;
            for (std::size_t i = 0; i < n && !found; ++i)
                found = matches(i, 1) || matches(i, n - 1);
            require(found, "Contour moved on reimport");
            o.plotted = Generator::polygon(s.pts, o.foil_um);
        }
        o.image = std::move(s);
    }
    require(index == layer.ops.size(), "Unexpected Gerber opening");
}

std::string id_text(const StencilPad& id) {
    return std::string(id.face == top ? "F.Paste " : "B.Paste ") +
           std::to_string(id.footprint) + "/" + std::to_string(id.pad);
}

void verify(const KiCadPcb& board, const StencilProcess& p, std::vector<Land>& lands, StencilTooling& out) {
    auto& openings = out.openings;
    double widest = p.min_web_um;
    for (const auto& o : openings) widest = std::max(widest, o.min_web_um);
    const detail::GerberBoxIndex index(openings.size(), [&](std::size_t i) { return openings[i].image.bbox(); });
    for (auto& l : lands) {
        const auto& r = l.rule;
        const auto tag = id_text(l.id);
        const double pane_web = r.pattern == Pattern::WindowPane ? r.pane_web_um : 0;
        for (std::size_t i = l.first; i < l.first + l.count; ++i) {
            const auto& o = openings[i];
            const auto& s = o.image;
            l.area += o.plotted.area_um2;
            check_steps(p, l.id.face, s);
            if (std::min(o.design.area_ratio, o.plotted.area_ratio) + 1e-12 < min_ratio(p))
                out.violations.push_back(tag + " area ratio");
            if (std::min(o.design.aspect_ratio, o.plotted.aspect_ratio) + 1e-12 < p.min_aspect)
                out.violations.push_back(tag + " aspect ratio");
            if (o.plotted.width_um + kZeroGap < powder_width(p)) out.violations.push_back(tag + " powder size");
            if (!via_clear(board, l.id.face, s, p.via_clearance_um)) out.violations.push_back(tag + " via clearance");
            for (auto j : index.query(s.bbox(), std::max(widest, pane_web), i + 1)) {
                const auto& other = openings[j];
                if (other.source.face != l.id.face) continue;
                const double limit = std::max({o.min_web_um, other.min_web_um, other.source == l.id ? pane_web : 0.0});
                if (dist_shape_shape(s, other.image) + kZeroGap < limit)
                    out.violations.push_back(tag + " web to " + id_text(other.source));
            }
            if (r.pattern == Pattern::PinInPaste || r.pattern == Pattern::Anchor) {
                const auto& own = board.footprints[l.id.footprint].pads[l.id.pad];
                for (const auto& fp : board.footprints)
                    for (const auto& pad : fp.pads)
                        if (&pad != &own && pad.on_layer(l.id.face == top ? "F.Cu" : "B.Cu") &&
                            dist_shape_shape(s, guard_shape(pad)) + kZeroGap < o.min_web_um)
                            out.violations.push_back(tag + " overprint near " + fp.reference + "." + pad.pad_number);
            }
        }
        const double coverage = l.area / l.source.nominal.area_um2;
        if (coverage < r.min_coverage - 1e-12 || coverage > r.max_coverage + 1e-12 ||
            (r.pattern == Pattern::WindowPane &&
             (coverage < 0.55 || coverage > 0.70 || std::abs(coverage - r.target_coverage) > 0.001)))
            out.violations.push_back(tag + " coverage");
    }
}

std::string report(const KiCadPcb& board, const StencilProcess& p, const std::vector<Land>& lands,
                   const StencilTooling& out) {
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::fixed << std::setprecision(8);
    json << "{\"ready\":" << (out.ready() ? "true" : "false") << ",\"evidence\":" << plot_json_string(p.evidence)
         << ",\"foil_um\":" << p.foil_um << ",\"powder_type\":" << static_cast<int>(p.powder)
         << ",\"min_area_ratio\":" << min_ratio(p) << ",\"min_web_um\":" << p.min_web_um << ",\"pockets\":[";
    for (const auto& pocket : p.pockets) {
        if (&pocket != &p.pockets.front()) json << ',';
        const auto [x0,y0,x1,y1] = pocket.bounds_um;
        json << "{\"face\":\"" << (pocket.face == top ? "Top" : "Bot") << "\",\"bounds_um\":["
             << x0 << ',' << y0 << ',' << x1 << ',' << y1 << "],\"foil_um\":" << pocket.foil_um << '}';
    }
    json << "],\"pads\":[";
    double before = 0, after = 0, foil = 1e7;
    std::map<std::string, double> worst;
    std::map<StencilFace, std::size_t> ordinal;
    for (const auto& l : lands) {
        const auto& fp = board.footprints[l.id.footprint];
        const double source = l.source.nominal.area_um2;
        before += source * l.foil;
        after += l.area * l.foil;
        if (&l != &lands.front()) json << ',';
        json << "{\"id\":" << plot_json_string(id_text(l.id)) << ",\"reference\":" << plot_json_string(fp.reference)
             << ",\"pad\":" << plot_json_string(fp.pads[l.id.pad].pad_number)
             << ",\"package\":" << plot_json_string(l.rule.package) << ",\"foil_um\":" << l.foil
             << ",\"min_web_um\":" << out.openings[l.first].min_web_um
             << ",\"source_um2\":" << source << ",\"plotted_um2\":" << l.area << ",\"coverage\":" << l.area / source
             << ",\"paste_volume_delta_pct\":" << 100 * (l.area / source - 1) << ",\"openings\":[";
        for (std::size_t i = l.first; i < l.first + l.count; ++i) {
            const auto& a = out.openings[i].plotted;
            const double ar = std::min(a.area_ratio, out.openings[i].design.area_ratio);
            auto& w = worst.try_emplace(l.rule.package, ar).first->second;
            w = std::min(w, ar);
            foil = std::min({foil, l.foil * ar / min_ratio(p), a.width_um / p.min_aspect});
            if (i != l.first) json << ',';
            json << "{\"plot_index\":" << ordinal[l.id.face]++ << ",\"area_ratio\":" << a.area_ratio
                 << ",\"aspect_ratio\":" << a.aspect_ratio << ",\"area_um2\":" << a.area_um2 << '}';
        }
        json << "]}";
    }
    json << "],\"recommended_max_foil_um\":" << std::floor(foil + 1e-9)
         << ",\"paste_volume_delta_pct\":" << 100 * (after / before - 1) << ",\"worst_area_ratio\":{";
    bool first = true;
    for (const auto& [key, ratio] : worst) {
        if (!first) json << ',';
        first = false;
        json << plot_json_string(key) << ':' << ratio;
    }
    json << '}';
    return json.str();
}

} // namespace

StencilTooling Generator::generate(const KiCadPcb& board, const StencilProcess& p) {
    StencilTooling out;
    std::vector<Land> lands;
    try {
        validate(p);
        collect(board, p, lands, out);
        auto front = plot(out.openings, top);
        auto back = plot(out.openings, bottom);
        reimport(out.openings, top, front);
        reimport(out.openings, bottom, back);
        verify(board, p, lands, out);
        out.json = report(board, p, lands, out);
        if (out.ready()) {
            out.top_gerber = std::move(front);
            out.bottom_gerber = std::move(back);
        }
    } catch (const std::invalid_argument& e) {
        out.openings.clear();
        out.violations.emplace_back(e.what());
        out.json = "{\"ready\":false";
    }
    out.json += ",\"violations\":[";
    for (const auto& error : out.violations) {
        if (&error != &out.violations.front()) out.json += ',';
        out.json += plot_json_string(error);
    }
    out.json += "]}\n";
    return out;
}

} // namespace kr
