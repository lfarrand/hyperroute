// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "aperture_check.hpp"

#include <array>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr::detail {
namespace {

struct Face {
    std::string name, function, extension;
    bool front, mask;
};

const std::array<Face, 4> faces{{
    {"F.Mask", "Soldermask,Top", ".gts", true, true},
    {"B.Mask", "Soldermask,Bot", ".gbs", false, true},
    {"F.Paste", "Paste,Top", ".gtp", true, false},
    {"B.Paste", "Paste,Bot", ".gbp", false, false},
}};

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

double value(const KiCadSExpr& node, std::string_view key, double inherited = 0) {
    const auto* field = node.find(key);
    return field ? field->number_at(1) : inherited;
}

bool on_face(const KiCadSExpr& node, const Face& face) {
    for (auto key : {"layers", "layer"}) {
        if (const auto* list = node.find(key)) {
            for (const auto& layer : list->items)
                if (layer.atom == face.name || layer.atom == "*" + face.name.substr(1)) return true;
        }
    }
    return false;
}

Vec2 y_up(Vec2 p) { return {p.x, -p.y}; }

// Offset a clockwise convex polygon. KiCad uses a parallel inset for a trapezoid.
// Its positive offset has round joins with a 5 um chord error and at least eight
// steps per turn. The RoundRect macro instead uses circles from the Gerber reader.
Shape offset_polygon(const std::vector<Vec2>& points, double margin, bool macro = false) {
    if (!margin) return Shape::polygon(points);
    std::vector<Vec2> result;
    auto normal = [](Vec2 edge) {
        const double length = norm(edge);
        require(length > 0, "Degenerate polygon edge");
        return Vec2{-edge.y, edge.x} * (1 / length);
    };
    constexpr double turn = 2 * std::numbers::pi;
    int steps = arc_chord_count(std::abs(margin), turn, macro ? 0.2 : 5, macro ? 24 : 8);
    if (macro) steps = ((steps + 7) / 8) * 8;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto p = points[i];
        const auto a = normal(p - points[(i + points.size() - 1) % points.size()]);
        const auto b = normal(points[(i + 1) % points.size()] - p);
        require(cross(a, b) < 0, "Non-convex aperture");
        if (margin < 0) {
            result.push_back(p + (a + b) * (margin / (1 + dot(a, b))));
        } else {
            const double angle = std::acos(std::clamp(dot(a, b), -1.0, 1.0));
            for (int j = 0; j * turn / steps < angle - 1e-10; ++j)
                result.push_back(p + rotate(a, -360.0 * j / steps) * margin);
            result.push_back(p + b * margin);
        }
    }
    return Shape::polygon(std::move(result));
}

// For an oblique RoundRect or oval, KiCad rotates the corner centers but
// leaves the circle primitives on the plot axes. Rotate the straight parts
// first so that the circle chords have the same orientation in both images.
Shape rounded_box(Vec2 half, double radius, const Transform& world, InputBudget& budget) {
    const double w = half.x - radius, h = half.y - radius;
    if (!radius) return world.apply(Shape::rect(-w, -h, w, h));
    if (std::fmod(world.rot_deg, 90.0) == 0) {
        if (!w || !h) return world.apply(Shape::capsule({-w, -h}, {w, h}, radius));
        return world.apply(offset_polygon({{-w, h}, {w, h}, {w, -h}, {-w, -h}}, radius, true));
    }
    std::vector<GerberShapeOp> parts;
    auto add = [&](const Shape& shape) { parts.emplace_back().shape = world.apply(shape); };
    if (w) add(Shape::rect(-w, -half.y, w, half.y));
    if (h) add(Shape::rect(-half.x, -h, half.x, h));
    add(Shape::circle({w, h}, radius));
    if (w) add(Shape::circle({-w, h}, radius));
    if (h) add(Shape::circle({w, -h}, radius));
    if (w && h) add(Shape::circle({-w, -h}, radius));
    auto image = plot_image(parts, {}, budget);
    require(image.size() == 1 && image.front().holes.empty(), "Invalid rounded aperture");
    return std::move(image.front());
}

Shape pad_outline(const KiCadPad& pad, const KiCadSExpr& node, Vec2 margin,
                  const Transform& world, InputBudget& budget) {
    const Vec2 half = pad.size_um * 0.5;
    const auto [x, y] = half + margin;
    if (pad.pad_shape == "circle") {
        require(x == y, "Unequal circle diameters");
        return Shape::circle(world.offset, x);
    }
    if (pad.pad_shape == "oval") {
        return rounded_box({x, y}, std::min(x, y), world, budget);
    }
    if (pad.pad_shape == "trapezoid") {
        const auto* delta = node.find("rect_delta");
        const double dx = delta ? delta->number_at(1) * 500 : 0;
        const double dy = delta ? delta->number_at(2) * 500 : 0;
        const auto [w, h] = half;
        require(std::abs(dx) < y && std::abs(dy) < x && !(dx && dy), "Unsupported trapezoid");
        return world.apply(offset_polygon({{-w + dy, h + dx}, {w - dy, h - dx},
                                           {w + dy, -h + dx}, {-w - dy, -h - dx}}, margin.x));
    }
    require(pad.pad_shape == "rect" || pad.pad_shape == "roundrect", "Unsupported pad shape " + pad.pad_shape);
    const double ratio = pad.pad_shape == "roundrect" ? pad.roundrect_rratio.value_or(0.25) : 0;
    require(ratio >= 0 && ratio <= 0.5, "Invalid corner radius");
    if (const auto* chamfer = node.find("chamfer")) {
        require(ratio == 0, "Mixed round and chamfered corners");
        const bool expand = margin.x > 0 && margin.x == margin.y;
        const auto [w, h] = expand ? half : half + margin;
        const double cut = 2 * std::min(w, h) * value(node, "chamfer_ratio");
        require(cut > 0 && cut < std::min(w, h), "Unsupported chamfer size");
        std::vector<Vec2> points;
        auto corner = [&](const char* name, Vec2 p, Vec2 before, Vec2 after) {
            if (std::any_of(chamfer->items.begin(), chamfer->items.end(),
                            [&](const auto& it) { return it.atom == name; })) {
                points.push_back(p + before * cut);
                points.push_back(p + after * cut);
            } else points.push_back(p);
        };
        corner("top_left", {-w, h}, {0, -1}, {1, 0});
        corner("top_right", {w, h}, {-1, 0}, {0, -1});
        corner("bottom_right", {w, -h}, {0, 1}, {-1, 0});
        corner("bottom_left", {-w, -h}, {1, 0}, {0, 1});
        return world.apply(offset_polygon(points, expand ? margin.x : 0));
    }
    // KiCad offsets a plain rectangle by the X margin at its corners.
    // Only a roundrect with unequal margins uses the final smaller side.
    double radius = pad.pad_shape == "rect" || margin.x == margin.y
                        ? 2 * std::min(half.x, half.y) * ratio + margin.x
                        : 2 * std::min(x, y) * ratio;
    radius = std::clamp(radius, 0.0, std::min(x, y));
    return rounded_box({x, y}, radius, world, budget);
}

struct Opening {
    std::string id;
    Shape shape;
    bool closed;
};

std::vector<Opening> openings(const KiCadPcb& pcb, const Face& face, InputBudget& budget) {
    const auto* setup = pcb.root.find("setup");
    const auto& board = setup ? *setup : pcb.root;
    require(!face.mask || value(board, "solder_mask_min_width") == 0, "Minimum mask web");
    const double global = value(board, face.mask ? "pad_to_mask_clearance" : "pad_to_paste_clearance");
    auto check_graphics = [&](const KiCadSExpr& parent) {
        for (const auto& n : parent.items) {
            if (!n.is_list || n.head() == "pad" || n.head() == "footprint" || n.head() == "module") continue;
            require(!on_face(n, face), "Non-pad artwork on " + face.name);
            if (face.mask && n.find("solder_mask") && n.find("layer") &&
                n.find("layer")->atom_at(1) == (face.front ? "F.Cu" : "B.Cu"))
                throw std::invalid_argument("Exposed copper graphic or track");
        }
    };
    check_graphics(pcb.root);
    std::vector<Opening> result;
    for (const auto& fp : pcb.footprints) {
        const auto& footprint = pcb.root.items.at(fp.top_level_index);
        check_graphics(footprint);
        const auto pads = footprint.find_all("pad");
        require(pads.size() == fp.pads.size(), "Incomplete pad record");
        const auto field = face.mask ? "solder_mask_margin" : "solder_paste_margin";
        const double inherited = value(footprint, field, global);
        const double ratio = value(footprint, "solder_paste_ratio", value(board, "pad_to_paste_clearance_ratio"));
        for (std::size_t i = 0; i < pads.size(); ++i) {
            const auto& node = *pads[i];
            const auto& pad = fp.pads[i];
            require(pad.has_layer_list, "Missing pad layers");
            if (!on_face(node, face)) continue;
            const auto id = "\"reference\":" + plot_json_string(fp.reference) + ",\"pad\":" +
                            plot_json_string(pad.pad_number) + ",\"pad_index\":" + std::to_string(i);
            require(!node.find("padstack") && !node.find("primitives"), "Unsupported pad stack or custom pad " + fp.reference);
            require(pad.size_um.x > 0 && pad.size_um.y > 0 && node.find("at"), "Incomplete pad geometry");
            // A technical-only pad already describes the opening. It has no land
            // to expand, even if a footprint or the pad itself specifies a margin.
            Vec2 m{};
            if (!pad.copper_layers.empty()) {
                const double abs = 1000 * value(node, field, inherited);
                const double rel = face.mask ? 0 : value(node, "solder_paste_margin_ratio", ratio);
                m = Vec2{abs, abs} + pad.size_um * rel;
            }
            const Vec2 half = pad.size_um * 0.5 + m;
            const bool closed = half.x <= 0 || half.y <= 0;
            // KiCad stores the back face in its final orientation. Only the local
            // drill offset still needs the absolute pad angle.
            const auto center = y_up(pad.position_um) + rotate(y_up(pad.drill_offset_um), pad.rotation_deg);
            const Transform world{center, pad.rotation_deg};
            result.push_back({id, pad_outline(pad, node, closed ? Vec2{} : m, world, budget), closed});
        }
    }
    if (face.mask) {
        for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
            const auto& via = pcb.vias[i];
            const std::string layer = face.front ? "F.Cu" : "B.Cu";
            if (via.start_layer != layer && via.end_layer != layer) continue;
            require(via.padstack_raw.empty() && !via.remove_unused_layers, "Unsupported via stack");
            const auto protection = resolve_via_protection(via.protection, pcb.via_defaults);
            const bool tent = (face.front ? protection.tent_front : protection.tent_back) == ViaFeature::Yes;
            const double radius = via.size_um / 2 + 1000 * global;
            result.push_back({"\"via_index\":" + std::to_string(i),
                              Shape::circle(y_up(via.position_um), radius > 0 ? radius : via.size_um / 2),
                              tent || radius <= 0});
        }
    }
    return result;
}

// Measure each connected difference separately. A boundary strip of length L
// and width d has area L*d and perimeter at least 2*L. Include hole perimeters
// so that the same test also applies to a closed annulus.
double difference_area(const Shape& shape, double tolerance) {
    double area = 0, perimeter = 0;
    auto ring = [&](const std::vector<Vec2>& pts, int sign) {
        double twice_area = 0;
        Vec2 a = pts.back();
        for (auto b : pts) {
            twice_area += cross(a - pts.front(), b - pts.front());
            perimeter += norm(b - a);
            a = b;
        }
        area += sign * std::abs(twice_area) / 2;
    };
    ring(shape.pts, 1);
    for (const auto& hole : shape.holes) ring(hole.pts, -1);
    return 2 * area > tolerance * perimeter ? area : 0;
}

std::string compare(const KiCadPcb& pcb, const Face& face, const std::filesystem::path& path,
                    ApertureReport& report) {
    InputBudget budget;
    const auto text = read_file(path.string());
    check_plot_commands(text, budget);
    auto plot = parse_gerber_layer(text, face.name, budget, false, true);
    require(plot.file_attributes[".FileFunction"] == face.function &&
            plot.file_attributes[".FilePolarity"] == (face.mask ? "Negative" : "Positive"),
            "Wrong file function or polarity");
    require(plot.file_attributes[".SameCoordinates"] == "Original", "Unknown plot origin");
    require(plot.unit == "mm" && (plot.precision_um == 0.001 || plot.precision_um == 0.01),
            "Unsupported plot precision");
    const auto pads = openings(pcb, face, budget);
    std::vector<GerberShapeOp> expected;
    for (const auto& pad : pads)
        if (!pad.closed) expected.emplace_back().shape = pad.shape;

    // Resolve dark and clear commands before subtraction. A clear flash can
    // uncover a hole in the image. A later dark flash can fill that hole.
    const auto actual_image = plot_image(plot.ops, {}, budget);
    const auto native_image = plot_image(expected, {}, budget);
    const auto missing = plot_image(expected, actual_image, budget);
    const auto extra = plot_image(plot.ops, native_image, budget);

    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(12);
    bool different = false;
    const double tolerance = 2 * plot.precision_um + 0.003;
    out << ",\"precision_um\":" << plot.precision_um << ",\"tolerance_um\":" << tolerance << ",\"differences\":[";
    auto emit = [&](const char* kind, const std::vector<Shape>& regions) {
        for (const auto& region : regions) {
            const double area = difference_area(region, tolerance);
            if (!area) continue;
            if (different) out << ',';
            different = true;
            const auto box = region.bbox();
            out << "{\"kind\":\"" << kind << "\",\"area_um2\":" << area << ",\"box_um\":["
                << box.x0 << ',' << -box.y1 << ',' << box.x1 << ',' << -box.y0 << "],\"sources\":[";
            bool first = true;
            for (const auto& pad : pads) {
                if (pad.closed && kind == std::string_view("missing")) continue;
                const auto bounds = pad.shape.bbox().inflated(tolerance);
                if (bounds.x1 < box.x0 || bounds.x0 > box.x1 || bounds.y1 < box.y0 || bounds.y0 > box.y1 ||
                    dist_shape_shape(region, pad.shape) > tolerance) continue;
                if (!first) out << ',';
                first = false;
                out << '{' << pad.id << '}';
            }
            out << "]}";
        }
    };
    emit("missing", missing);
    emit("extra", extra);
    out << "],\"status\":\"" << (different ? "different" : "match") << '"';
    report.different |= different;
    return out.str();
}

}  // namespace

ApertureReport check_apertures(const std::string& board, const std::filesystem::path& folder) {
    const auto pcb = read_kicad_pcb_file(board);
    ApertureReport report;
    std::ostringstream out;
    out << "{\"schema_version\":1,\"coordinates\":\"board_um_y_down\",\"layers\":[";
    for (const auto& face : faces) {
        if (&face != &faces.front()) out << ',';
        out << "{\"layer\":" << plot_json_string(face.name);
        try {
            std::filesystem::path path;
            auto suffix = "-" + face.name + ".gbr";
            suffix[2] = '_';
            for (const auto& entry : std::filesystem::directory_iterator(folder)) {
                const auto name = entry.path().filename().string();
                if (!name.ends_with(suffix) && !name.ends_with(face.extension)) continue;
                require(path.empty() && entry.is_regular_file(), "Ambiguous plot file");
                path = entry.path();
            }
            require(!path.empty(), "Missing plot file");
            out << compare(pcb, face, path, report);
        } catch (const std::exception& e) {
            report.unknown = true;
            out << ",\"status\":\"unknown\",\"reason\":" << plot_json_string(e.what());
        }
        out << '}';
    }
    out << "],\"status\":\"" << (report.different ? "different" : report.unknown ? "unknown" : "match") << "\"}";
    report.json = out.str();
    return report;
}

}  // namespace kr::detail
