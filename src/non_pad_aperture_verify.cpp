// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/non_pad_aperture_verify.hpp"

#include <numbers>
#include <stdexcept>

#include "aperture_check.hpp"
#include "board_shapes.hpp"

namespace kr {
namespace {

using Node = KiCadSExpr;
constexpr double pi = std::numbers::pi;

void require(bool ok, const std::string& why) {
    if (!ok) throw std::invalid_argument(why);
}

Vec2 flip(Vec2 p) { return {p.x, -p.y}; }

Box board_box(const Shape& region) {
    const auto b = region.bbox();
    return {b.x0, -b.y1, b.x1, -b.y0};
}

double value(const Node& node, std::string_view key, double fallback = 0) {
    const auto* field = node.find(key);
    return field ? field->number_at(1) : fallback;
}

struct Face {
    std::string name, function;
    bool mask, front;

    bool includes(const Node& node) const {
        for (const auto& list : node.items) {
            if (list.head() != "layer" && list.head() != "layers") continue;
            for (const auto& layer : list.items)
                if (layer.atom == name || layer.atom == "*" + name.substr(1)) return true;
        }
        return false;
    }
};

struct Artwork {
    std::vector<GerberShapeOp> ops;
    std::vector<std::string> ids;
    InputBudget budget;

    void add(const std::string& id, Shape shape) {
        const auto b = shape.bbox();
        require(valid_length_um(std::abs(b.x0)) && valid_length_um(std::abs(b.x1)) &&
                valid_length_um(std::abs(b.y0)) && valid_length_um(std::abs(b.y1)), "Opening outside board range");
        budget.expand(1, 1 + shape.pts.size());
        for (const auto& hole : shape.holes) budget.expand(1, 1 + hole.pts.size());
        ops.emplace_back().shape = std::move(shape);
        ids.push_back(id);
    }
};

// Match the Gerber reader's 0.2 um chord bound and cap subdivision. The
// centreline is reconstructed from the three board points, never the plot.
int arc_steps(double r, double sweep) {
    const int minimum = std::max(4, static_cast<int>(std::ceil(16 * std::abs(sweep) / pi)));
    return arc_chord_count(r, sweep, 0.2, minimum);
}

void sweep_points(std::vector<Vec2>& path, Vec2 center, double radius, double start, double sweep, int steps) {
    for (int i = 0; i < steps; ++i) {
        const double angle = start + sweep * i / steps;
        path.push_back(center + Vec2{std::cos(angle), std::sin(angle)} * radius);
    }
}

Shape arc_stroke(const detail::BoardEdge& edge, double half) {
    const Vec2 u = *edge.mid - edge.a, v = edge.b - edge.a;
    const double det = 2 * cross(u, v);
    require(std::abs(det) > kZeroGap, "Ambiguous arc");
    const Vec2 center = edge.a + Vec2{v.y * dot(u, u) - u.y * dot(v, v),
                                       u.x * dot(v, v) - v.x * dot(u, u)} * (1 / det);
    const Vec2 a = edge.a - center, b = edge.b - center;
    const double r = norm(a), start = std::atan2(a.y, a.x);
    double sweep = std::atan2(cross(a, b), dot(a, b));
    if (sweep * det < 0) sweep += std::copysign(2 * pi, det);
    // The reader approximates tight and nearly closed arcs by a disk.
    require(r > half + 0.0001 && std::abs(sweep) < 2 * pi - 0.05, "Unsupported tight arc");
    const int steps = arc_steps(r + half, sweep);
    const int cap = ((arc_chord_count(half, 2 * pi, 0.2, 24) + 7) / 8) * 4;
    const double turn = std::copysign(pi, sweep);
    std::vector<Vec2> path;
    sweep_points(path, center, r + half, start, sweep, steps);
    sweep_points(path, edge.b, half, start + sweep, turn, cap);
    sweep_points(path, center, r - half, start + sweep, -sweep, steps);
    sweep_points(path, edge.a, half, start + pi, turn, cap);
    return Shape::polygon(std::move(path));
}

Shape circle_artwork(Vec2 center, double radius, double half, bool filled) {
    if (filled || radius <= half) return Shape::circle(center, radius + half);
    // KiCad draws two half turns with the same subdivision on both rims.
    const int n = 2 * arc_steps(radius + half, pi);
    Shape ring = Shape::polygon({});
    sweep_points(ring.pts, center, radius + half, 0, 2 * pi, n);
    ring.holes.push_back(Shape::polygon({}));
    sweep_points(ring.holes.front().pts, center, radius - half, 0, 2 * pi, n);
    return ring;
}

void graphic(Artwork& out, const std::string& id, const Node& node, const Face& face, const Transform& frame) {
    require(node.find_all("layer").size() == 1 && node.find("layer")->size() == 2 && !node.find("layers") &&
            !node.find("mirror") && !node.find("transform") && !node.find("angle") && !node.find("at") &&
            !node.find("rotate") && !node.find("scale"), "Ambiguous layer or transform");
    for (auto key : {"start", "mid", "end", "center", "pts", "stroke", "fill", "width"})
        require(node.find_all(key).size() <= 1, "Duplicate graphic field");
    if (const auto* points = node.find("pts"))
        for (const auto* xy : points->find_all("xy")) require(xy->size() == 3, "Incomplete polygon vertex");
    const auto* stroke = node.find("stroke");
    require(!stroke || (!node.find("width") && stroke->find_all("width").size() == 1 &&
                        stroke->find_all("type").size() <= 1), "Ambiguous stroke");
    const auto* style = stroke ? stroke->find("type") : nullptr;
    require(!style || style->atom_at(1) == "solid" || style->atom_at(1) == "default", "Unsupported stroke");
    const double half = 500 * value(stroke ? *stroke : node, "width");
    const auto* fill = node.find("fill");
    const bool filled = fill ? fill->atom_at(1) == "yes" || fill->atom_at(1) == "solid"
                             : node.head().ends_with("_poly");
    require(!fill || filled || fill->atom_at(1) == "no" || fill->atom_at(1) == "none", "Unsupported fill");
    const auto path = detail::read_outline_shape(node, [&](Vec2 p) { return frame.apply(flip(p)); }, face.name);
    using Kind = detail::OutlineShape::Kind;
    require(path.kind == Kind::Circle || path.kind == Kind::Open || path.kind == Kind::Closed,
            "Unsupported or incomplete graphic");
    require(half >= 0 && (filled || half > 0) && !(filled && path.kind == Kind::Open), "Invalid fill or width");
    if (path.kind == Kind::Circle) {
        out.add(id, circle_artwork(path.center, path.radius_um, half, filled));
        return;
    }
    require(path.kind == Kind::Open || path.edges.size() >= 3, "Degenerate outline");
    std::vector<Vec2> vertices;
    for (const auto& edge : path.edges) {
        if (filled) {
            require(!edge.mid, "Unsupported curved fill");
            vertices.push_back(edge.a);
        }
        if (half > 0) out.add(id, edge.mid ? arc_stroke(edge, half) : Shape::capsule(edge.a, edge.b, half));
    }
    if (filled) out.add(id, Shape::polygon(std::move(vertices)));
}

// The KiCad RoundRect macro rotates the corner centres, keeping the four
// circular flashes aligned with the plot axes even for an oblique rectangle.
void pad_shape(Artwork& out, const std::string& id, const KiCadPad& pad, const Node& node, Vec2 margin) {
    const auto* at = node.find("at");
    require(at && node.find_all("at").size() == 1 && (at->size() == 3 || at->size() == 4) &&
            !node.find("mirror") && !node.find("transform"), "Ambiguous pad transform");
    if (at->size() == 4) require(at->number_at(3) == pad.rotation_deg, "Invalid pad rotation");
    require(!node.find("padstack") && !node.find("primitives") && !node.find("chamfer") &&
            (pad.pad_shape == "circle" || pad.pad_shape == "oval" || pad.pad_shape == "rect" ||
             pad.pad_shape == "roundrect"), "Unsupported pad geometry " + pad.pad_shape);
    const Vec2 half = pad.size_um * 0.5 + margin;
    require(pad.size_um.x > 0 && pad.size_um.y > 0, "Missing pad dimensions");
    if (half.x <= 0 || half.y <= 0) return;
    const Transform world{flip(pad.position_um) + rotate(flip(pad.drill_offset_um), pad.rotation_deg), pad.rotation_deg};
    const double small = std::min(half.x, half.y);
    if (pad.pad_shape == "circle" || pad.pad_shape == "oval") {
        require(pad.pad_shape != "circle" || half.x == half.y, "Unequal circle diameters");
        if (half.x == half.y) {
            out.add(id, Shape::circle(world.offset, small));
            return;
        }
    }
    const double ratio = pad.pad_shape == "roundrect" ? pad.roundrect_rratio.value_or(0.25) : 0;
    require(ratio >= 0 && ratio <= 0.5, "Invalid roundrect ratio");
    const double corner = pad.pad_shape == "roundrect" && margin.x != margin.y
                              ? 2 * small * ratio
                              : std::min(pad.size_um.x, pad.size_um.y) * ratio + margin.x;
    const double r = pad.pad_shape == "oval" ? small : std::clamp(corner, 0.0, small);
    const double x = half.x - r, y = half.y - r;
    if (x > 0) out.add(id, world.apply(Shape::rect(-x, -half.y, x, half.y)));
    if (r == 0) return;
    if (y > 0) out.add(id, world.apply(Shape::rect(-half.x, -y, half.x, y)));
    auto corner_flash = [&](Vec2 p) { out.add(id, Shape::circle(world.apply(p), r)); };
    corner_flash({x, y});
    if (x) corner_flash({-x, y});
    if (y) corner_flash({x, -y});
    if (x && y) corner_flash({-x, -y});
}

void collect(const KiCadPcb& board, const Face& face, Artwork& out, ApertureLayerReport& report) {
    const auto* setup = board.root.find("setup");
    const auto& settings = setup ? *setup : board.root;
    require(!face.mask || value(settings, "solder_mask_min_width") == 0, "Unsupported mask web compensation");
    const double global = value(settings, face.mask ? "pad_to_mask_clearance" : "pad_to_paste_clearance");
    auto scan = [&](const Node& parent, const KiCadFootprint* fp) {
        std::size_t pad_index = 0;
        for (const auto& n : parent.items) {
            if (!n.is_list || n.head() == "footprint" || n.head() == "module") continue;
            const bool pad = n.head() == "pad";
            const auto index = pad_index;
            if (pad) ++pad_index;
            const auto* layer = n.find("layer");
            const bool exposed = face.mask && n.find("solder_mask") && layer && layer->size() > 1 &&
                                 layer->atom_at(1) == (face.front ? "F.Cu" : "B.Cu");
            if (!exposed && !face.includes(n) && !(pad && !n.find("layers"))) continue;
            std::string id = (fp ? fp->reference + "/" : "board/") + n.head() + "@" + std::to_string(n.byte_start);
            try {
                if (const auto* uuid = n.find("uuid")) id += " " + uuid->atom_at(1);
                require(!exposed, "Exposed copper graphic or track");
                Transform frame{};
                if (fp) {
                    // The board file already stores mirrored back-side coordinates.
                    const auto* at = parent.find("at");
                    require(at && (at->size() == 3 || at->size() == 4) && parent.find_all("at").size() == 1 &&
                            parent.find_all("layer").size() == 1 && (fp->layer == "F.Cu" || fp->layer == "B.Cu") &&
                            !parent.find("mirror") && !parent.find("transform"), "Ambiguous footprint transform");
                    frame = {flip(fp->position_um), at->size() == 4 ? at->number_at(3) : 0};
                }
                if (!pad) {
                    require(n.head().starts_with(fp ? "fp_" : "gr_"), "Unsupported artwork");
                    graphic(out, id, n, face, frame);
                    continue;
                }
                require(fp && n.find_all("layers").size() == 1 && !layer, "Ambiguous pad layers");
                const auto& p = fp->pads.at(index);
                Vec2 margin{};
                if (!p.copper_layers.empty()) {
                    id += " copper " + p.pad_number;
                    const auto field = face.mask ? "solder_mask_margin" : "solder_paste_margin";
                    const double absolute = 1000 * value(n, field, value(parent, field, global));
                    const double ratio = face.mask ? 0 : value(n, "solder_paste_margin_ratio",
                        value(parent, "solder_paste_ratio", value(settings, "pad_to_paste_clearance_ratio")));
                    margin = Vec2{absolute, absolute} + p.size_um * ratio;
                } else {
                    id += " technical";
                }
                pad_shape(out, id, p, n, margin);
            } catch (const std::exception& error) {
                report.unknown.push_back(id + ": " + error.what());
            }
        }
    };
    scan(board.root, nullptr);
    for (const auto& fp : board.footprints) scan(board.root.items.at(fp.top_level_index), &fp);
    if (!face.mask) return;
    const std::string copper = face.front ? "F.Cu" : "B.Cu";
    for (const auto& via : board.vias) {
        if (via.start_layer != copper && via.end_layer != copper) continue;
        const std::string id = "via@" + std::to_string(via.byte_start);
        require(via.padstack_raw.empty() && !via.remove_unused_layers, id + ": Unsupported via stack");
        const auto protection = board.effective_protection(via);
        const double r = via.size_um / 2 + 1000 * global;
        if (r > 0 && (face.front ? protection.tent_front : protection.tent_back) != ViaFeature::Yes)
            out.add(id, Shape::circle(flip(via.position_um), r));
    }
}

struct Measures {
    double area = 0, perimeter = 0;

    explicit Measures(const Shape& region) {
        auto ring = [&](const std::vector<Vec2>& points, int sign) {
            double twice = 0;
            Vec2 a = points.back();
            for (const auto b : points) {
                twice += cross(a - points.front(), b - points.front());
                perimeter += norm(b - a);
                a = b;
            }
            area += sign * std::abs(twice) / 2;
        };
        ring(region.pts, 1);
        for (const auto& hole : region.holes) ring(hole.pts, -1);
    }
};

void audit(const Face& face, const std::vector<Shape>& image, const ApertureLimits& limits, ApertureLayerReport& report) {
    const auto copper = limits.protected_copper.find(face.name);
    for (std::size_t i = 0; i < image.size(); ++i) {
        const auto& opening = image[i];
        const Measures m(opening);
        report.expected_um2 += m.area;
        auto check = [&](const char* rule, double actual, double limit, Box box) {
            if (actual < limit) report.violations.push_back({rule, box, actual, limit});
        };
        if (!face.mask) {
            if (limits.min_area_ratio > 0) {
                require(limits.stencil_um > 0, "Missing stencil thickness");
                check("paste_area_ratio", m.area / (m.perimeter * limits.stencil_um),
                      limits.min_area_ratio, board_box(opening));
            }
            continue;
        }
        if (limits.min_web_um > 0) {
            for (std::size_t j = 0; j < i; ++j) {
                Box pair = board_box(opening);
                pair.add(board_box(image[j]));
                check("mask_web", dist_shape_shape(opening, image[j]), limits.min_web_um, pair);
            }
        }
        if (limits.min_clearance_um > 0 && copper != limits.protected_copper.end()) {
            const auto native = Transform{{}, 180, true}.apply(opening);
            for (const auto& land : copper->second)
                check("mask_clearance", dist_shape_shape(native, land), limits.min_clearance_um, board_box(opening));
        }
    }
}

void compare(const Face& face, Artwork& artwork, const std::string& text, const ApertureLimits& limits,
             ApertureLayerReport& report) {
    auto& budget = artwork.budget;
    detail::check_plot_commands(text, budget);
    auto plot = parse_gerber_layer(text, face.name, budget, false, true);
    require(plot.file_attributes[".FileFunction"] == face.function &&
            plot.file_attributes[".FilePolarity"] == (face.mask ? "Negative" : "Positive") &&
            plot.file_attributes[".SameCoordinates"] == "Original", "Wrong face, polarity or origin");
    require(plot.unit == "mm" && (plot.precision_um == 0.001 || plot.precision_um == 0.01), "Unsupported precision");
    report.precision_um = plot.precision_um;
    const double allowance = 2 * plot.precision_um + 0.003;
    const double tolerance = std::min(limits.max_tolerance_um.value_or(allowance), allowance);
    require(tolerance >= 0, "Invalid boundary tolerance");
    report.tolerance_um = tolerance;
    const auto expected = detail::plot_image(artwork.ops, {}, budget);
    const auto actual = detail::plot_image(plot.ops, {}, budget);
    audit(face, expected, limits, report);
    for (const auto& region : actual) report.plotted_um2 += Measures(region).area;

    detail::GerberBoxIndex sources(artwork.ops.size(), [&](auto i) { return artwork.ops[i].shape.bbox(); });
    using Kind = ApertureDifference::Kind;
    auto subtract = [&](Kind kind, const auto& ops, const std::vector<Shape>& other) {
        detail::GerberBoxIndex index(other.size(), [&](auto i) { return other[i].bbox(); });
        for (const auto& region : detail::plot_image(ops, other, budget)) {
            const Measures m(region);
            // A rounding strip has two long sides. Never dismiss a detached
            // deletion (or extra island) on its area/perimeter ratio alone.
            if (2 * m.area <= tolerance * m.perimeter) {
                const auto near = index.query(region.bbox(), tolerance);
                if (std::any_of(near.begin(), near.end(), [&](auto i) {
                        return std::all_of(region.pts.begin(), region.pts.end(),
                                           [&](Vec2 p) { return dist_point_shape(p, other[i]) <= tolerance; });
                    })) continue;
            }
            ApertureDifference diff{kind, board_box(region), m.area, {}};
            for (auto i : sources.query(region.bbox(), tolerance)) {
                if (!diff.sources.empty() && diff.sources.back() == artwork.ids[i]) continue;
                const auto& source = artwork.ops[i].shape;
                if (dist_shape_shape(region, source) > tolerance) continue;
                // The rim of a surviving pad may merely touch a deleted drawing.
                // Attribute losses only to sources that actually cover lost area.
                if (kind == Kind::Missing) {
                    GerberShapeOp piece;
                    piece.shape = region;
                    double remaining = 0;
                    for (const auto& residual : detail::plot_image({piece}, {source}, budget))
                        remaining += Measures(residual).area;
                    if (remaining >= m.area - 1e-5) continue;
                }
                diff.sources.push_back(artwork.ids[i]);
            }
            report.differences.push_back(std::move(diff));
        }
    };
    subtract(Kind::Missing, artwork.ops, actual);
    subtract(Kind::Extra, plot.ops, expected);
    report.status = report.differences.empty() ? ApertureStatus::Match : ApertureStatus::Different;
}

}  // namespace

ApertureReports verify_non_pad_apertures(const KiCadPcb& board, const AperturePlots& plots, const ApertureLimits& limits) {
    ApertureReports results;
    for (const Face& face : {Face{"F.Mask", "Soldermask,Top", true, true}, Face{"B.Mask", "Soldermask,Bot", true, false},
                             Face{"F.Paste", "Paste,Top", false, true}, Face{"B.Paste", "Paste,Bot", false, false}}) {
        auto& report = results[face.name];
        try {
            Artwork artwork;
            collect(board, face, artwork, report);
            if (!report.unknown.empty()) continue;
            const auto plot = plots.find(face.name);
            require(plot != plots.end(), "Missing plot");
            compare(face, artwork, plot->second, limits, report);
        } catch (const std::exception& error) {
            report = {};
            report.unknown.push_back(error.what());
        }
    }
    return results;
}

}  // namespace kr
