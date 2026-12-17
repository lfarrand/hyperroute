// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/net_bounds.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "kr/kicad_pcb.hpp"
#include "kr/sexpr.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

// The JSON reader decodes escapes. Check raw UTF-8 and reject control codes in net names.
bool valid_name(std::string_view name) {
    if (name.find_first_not_of(' ') == name.npos) return false;
    for (std::size_t i = 0; i < name.size();) {
        const auto c = static_cast<unsigned char>(name[i++]);
        if (c < 0x20 || c == 0x7f) return false;
        if (c < 0x80) continue;
        if (c < 0xc2 || c > 0xf4) return false;
        const unsigned extra = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        if (extra > name.size() - i) return false;
        const auto first = static_cast<unsigned char>(name[i]);
        if ((c == 0xe0 && first < 0xa0) || (c == 0xed && first >= 0xa0) ||
            (c == 0xf0 && first < 0x90) || (c == 0xf4 && first >= 0x90)) return false;
        for (unsigned n = 0; n < extra; ++n)
            if ((name[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

}  // namespace

NetBoundsMap parse_net_bounds_json(std::string_view text) {
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
    const auto& fields = root.obj_val;
    if (fields.size() != 2 || !fields.contains("schema_version") || !fields.contains("nets") ||
        fields.at("schema_version").kind != Kind::Number || fields.at("schema_version").num_val != 1 ||
        fields.at("nets").obj_val.empty())
        throw std::invalid_argument("Specify only schema_version 1 and a nonempty nets object.");

    NetBoundsMap bounds;
    for (const auto& [name, entry] : fields.at("nets").obj_val) {
        if (!valid_name(name)) throw std::invalid_argument("Invalid net name.");
        if (entry.obj_val.empty()) throw std::invalid_argument("Specify a bound for net " + name);
        auto& b = bounds[name];
        for (const auto& [key, value] : entry.obj_val) {
            if (value.kind != Kind::Number || value.num_val <= 0)
                throw std::invalid_argument("Specify a positive number for " + name + " / " + key);
            if (key == "max_area_mm2") b.max_area_mm2 = value.num_val;
            else if (key == "max_length_mm") b.max_length_mm = value.num_val;
            else if (key == "min_width_mm") b.min_width_mm = value.num_val;
            else throw std::invalid_argument("Unknown bound for " + name + " / " + key);
        }
    }
    return bounds;
}

namespace {

constexpr double unlimited = std::numeric_limits<double>::infinity();

// Pads and plated holes connect tracks. Only a track limits the path width.
struct Conductor {
    std::vector<Shape> shapes;
    std::vector<std::string> layers;
    double width_mm = unlimited;
};

bool common_layer(const Conductor& a, const Conductor& b) {
    for (const auto& l : a.layers)
        if (std::find(b.layers.begin(), b.layers.end(), l) != b.layers.end()) return true;
    return false;
}

double gap(const Conductor& a, const Conductor& b) {
    double best = unlimited;
    for (const auto& s : a.shapes)
        for (const auto& t : b.shapes) best = std::min(best, dist_shape_shape(s, t));
    return best;
}

// Prim's algorithm on the projected pad outlines. This is a reference length.
double pad_gap_tree(const std::vector<Conductor>& pads) {
    std::vector<double> nearest(pads.size(), unlimited);
    std::vector<bool> used(pads.size());
    nearest[0] = 0;
    double total = 0;
    for (std::size_t k = 0; k < pads.size(); ++k) {
        const auto i = static_cast<std::size_t>(std::min_element(nearest.begin(), nearest.end()) - nearest.begin());
        total += nearest[i];
        used[i] = true;
        nearest[i] = unlimited;
        for (std::size_t j = 0; j < pads.size(); ++j)
            if (!used[j]) nearest[j] = std::min(nearest[j], gap(pads[i], pads[j]));
    }
    return total;
}

// Extend the widest path from pad zero. The last pad sets the common width.
// A narrow stub cannot reduce the result if a wider path connects all pads.
double path_width(const std::vector<Conductor>& parts, std::size_t pads) {
    std::vector<double> best(parts.size(), 0);
    best[0] = unlimited;
    std::size_t left = pads;
    for (;;) {
        const auto it = std::max_element(best.begin(), best.end());
        const auto i = static_cast<std::size_t>(it - best.begin());
        const double width = *it;
        if (width <= 0) return 0;
        if (i < pads && --left == 0) return width;
        *it = -1;
        for (std::size_t j = 0; j < parts.size(); ++j) {
            const double candidate = std::min(width, parts[j].width_mm);
            if (best[j] >= 0 && best[j] < candidate && common_layer(parts[i], parts[j]) &&
                gap(parts[i], parts[j]) <= kZeroGap) best[j] = candidate;
        }
    }
}

// KiCad stores board dimensions in signed 32-bit nanometers.
bool valid(Vec2 p) {
    return std::abs(p.x) <= 2147483.648 && std::abs(p.y) <= 2147483.648;
}

bool positive(double v) {
    return v > 0 && v <= 2147483.647;
}

bool has_xy(const KiCadSExpr& node, std::string_view field) {
    const auto* xy = node.find(field);
    return xy && xy->size() >= 3;
}

std::vector<Shape> pad_shapes(const KiCadPad& p, const KiCadSExpr* node) {
    if (!valid(p.position_um) || !valid(p.drill_offset_um) || !std::isfinite(p.rotation_deg) ||
        !positive(p.size_um.x) || !positive(p.size_um.y) ||
        (p.pad_shape == "circle" && p.size_um.x != p.size_um.y) ||
        (node && (!has_xy(*node, "at") || node->find("padstack") || node->find("chamfer"))))
        return {};
    if (p.pad_shape == "rect" || p.pad_shape == "circle" || p.pad_shape == "oval")
        return {p.copper_shape_world()};
    if (p.pad_shape != "roundrect" || !node) return {};
    const auto* ratio = node->find("roundrect_rratio");
    if (!ratio || ratio->size() < 2) return {};
    const double t = ratio->number_at(1);
    if (!(t >= 0 && t <= 0.5)) return {};
    if (t == 0) return {p.copper_shape_world()};

    // Two bars and four disks give the exact corner radius at any rotation.
    const double r = t * std::min(p.size_um.x, p.size_um.y);
    const double x = p.size_um.x / 2 - r, y = p.size_um.y / 2 - r;
    const Vec2 center = p.position_um + rotate(p.drill_offset_um, -p.rotation_deg);
    std::vector<Shape> shapes;
    KiCadPad bar = p;
    bar.pad_shape = "rect";
    for (Vec2 size : {Vec2{2 * x, p.size_um.y}, Vec2{p.size_um.x, 2 * y}}) {
        bar.size_um = size;
        if (size.x > 0 && size.y > 0) shapes.push_back(bar.copper_shape_world());
    }
    for (double dx : {-x, x})
        for (double dy : {-y, y})
            shapes.push_back(Shape::circle(center + rotate({dx, dy}, -p.rotation_deg), r));
    return shapes;
}

// Keep the original millimetres if the track has not changed. The conversion
// to micrometres can map two adjacent widths to the same double.
double track_mm(double um, const KiCadSExpr* field, std::size_t index) {
    if (field && field->size() > index) {
        const double mm = field->number_at(index);
        if (mm * 1000 == um) return mm;
    }
    const double nm = std::round(um * 1000);
    return nm / 1000 == um ? nm / 1e6 : um / 1000;
}

double track_length_nm(const KiCadSegment& track, const KiCadSExpr* node) {
    const auto* start = node ? node->find("start") : nullptr;
    const auto* end = node ? node->find("end") : nullptr;
    auto delta = [&](double a, double b, std::size_t axis) {
        const double from = track_mm(a, start, axis);
        const double to = track_mm(b, end, axis);
        // Subtract exact nanometres only when both coordinates are on the grid.
        // The span can exceed INT32_MAX. Keep the span and diagonal in double.
        const double x = std::round(from * 1e6), y = std::round(to * 1e6);
        if (x / 1e6 == from && y / 1e6 == to) return y - x;
        return (to - from) * 1e6;
    };
    return norm({delta(track.start_um.x, track.end_um.x, 1),
                 delta(track.start_um.y, track.end_um.y, 2)});
}

struct LayerArea {
    std::vector<Shape> masks;
    std::vector<Shape> copper;
};

struct Measurements {
    std::optional<double> area, length, width, tree;
};

bool has_arc(const KiCadPcb& pcb, const std::string& name) {
    for (const auto* arc : pcb.root.find_all("arc")) {
        const auto* net = arc->find("net");
        if (!net || net->size() < 2) continue;
        const auto& ref = net->atom_at(1);
        if (net->items[1].quoted) {
            if (ref == name) return true;
        } else {
            int id = 0;
            const auto [end, ec] = std::from_chars(ref.data(), ref.data() + ref.size(), id);
            if (ec == std::errc{} && end == ref.data() + ref.size()) {
                if (const auto* n = pcb.find_net_by_id(id); n && n->name == name) return true;
            } else if (ref == name) return true;
        }
    }
    return false;
}

std::string measure(const KiCadPcb& pcb, const std::string& name, const NetBounds& limits,
                    Measurements& m) {
    if (!pcb.find_net(name)) return "Unknown net.";
    if (has_arc(pcb, name)) return "The audit cannot measure a routed arc.";
    std::map<std::string, LayerArea> layers;
    for (const auto& l : pcb.copper_layer_names()) layers.emplace(l, LayerArea{});
    std::vector<Conductor> parts;
    for (const auto& fp : pcb.footprints) {
        const auto* node = fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()
                               ? &pcb.root.items[fp.top_level_index] : nullptr;
        const auto nodes = node ? node->find_all("pad") : std::vector<const KiCadSExpr*>{};
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& pad = fp.pads[i];
            if (pad.net_name != name) continue;
            const auto* pn = i < nodes.size() ? nodes[i] : nullptr;
            auto shapes = pad_shapes(pad, pn);
            const bool plated = pad.pad_type == "thru_hole";
            if (shapes.empty() || pad.copper_layers.empty() || (node && !has_xy(*node, "at")) ||
                (!plated && (pad.copper_layers.size() != 1 || pad.drill_um != 0 ||
                             (pad.pad_type != "smd" && pad.pad_type != "connect"))))
                return "Invalid or unsupported pad geometry.";
            for (const auto& layer : pad.copper_layers) {
                if (!layers.contains(layer)) return "Invalid pad layer.";
                auto& mask = layers.at(layer).masks;
                mask.insert(mask.end(), shapes.begin(), shapes.end());
            }
            if (plated) {
                const auto* drill = pn ? pn->find("drill") : nullptr;
                if (!positive(pad.drill_um) || pad.drill_um >= std::min(pad.size_um.x, pad.size_um.y) ||
                    (drill && drill->size() >= 2 && drill->atom_at(1) == "oval"))
                    return "Invalid or unsupported pad drill.";
                for (auto& shape : shapes)
                    shape.holes.push_back(Shape::circle(pad.position_um, pad.drill_um / 2));
            }
            parts.push_back({std::move(shapes), pad.copper_layers});
        }
    }
    const auto pads = parts.size();
    if (pads < 2) return "The net needs at least two pads.";
    const double tree = pad_gap_tree(parts);
    double length_nm = 0;
    for (const auto* s : pcb.segments_on_net(name)) {
        const auto* node = s->top_level_index > 0 && s->top_level_index < pcb.root.size()
                               ? &pcb.root.items[s->top_level_index] : nullptr;
        if (!valid(s->start_um) || !valid(s->end_um) || !positive(s->width_um) ||
            s->length_um() <= kZeroGap || !layers.contains(s->layer) ||
            (node && (!has_xy(*node, "start") || !has_xy(*node, "end"))))
            return "Invalid track geometry or layer.";
        length_nm += track_length_nm(*s, node);
        const double width_mm = track_mm(s->width_um, node ? node->find("width") : nullptr, 1);
        auto shape = Shape::capsule(s->start_um, s->end_um, s->width_um / 2);
        layers.at(s->layer).copper.push_back(shape);
        parts.push_back({{std::move(shape)}, {s->layer}, width_mm});
    }
    for (const auto* v : pcb.vias_on_net(name)) {
        if (!valid(v->position_um) || !positive(v->size_um) || !positive(v->drill_um) ||
            v->drill_um >= v->size_um || v->span_layers.size() < 2 || v->remove_unused_layers ||
            !v->padstack_raw.empty() || !v->backdrill_start_layer.empty() ||
            (v->top_level_index > 0 && v->top_level_index < pcb.root.size() &&
             !has_xy(pcb.root.items[v->top_level_index], "at")))
            return "Invalid or unsupported via geometry.";
        auto land = Shape::circle(v->position_um, v->size_um / 2);
        const auto hole = Shape::circle(v->position_um, v->drill_um / 2);
        for (const auto& layer : v->span_layers) {
            if (!layers.contains(layer)) return "Invalid via layer.";
            auto& area = layers.at(layer);
            area.copper.push_back(land);
            area.masks.push_back(hole);
        }
        land.holes.push_back(hole);
        parts.push_back({{std::move(land)}, v->span_layers});
    }
    if (limits.max_area_mm2) {
        double sum = 0;
        for (auto& [layer, area] : layers) {
            if (area.copper.empty()) continue;
            const double excluded = solid_union_area(area.masks);
            area.masks.insert(area.masks.end(), area.copper.begin(), area.copper.end());
            sum += solid_union_area(area.masks) - excluded;
        }
        if (!std::isfinite(sum) || sum < -0.001) return "Invalid copper area.";
        m.area = std::round(std::max(0.0, sum) * 1000) / 1e9;
    }
    m.tree = tree / 1000;
    m.length = length_nm / 1e6;
    const double width = path_width(parts, pads);
    if (width == unlimited) {
        if (limits.min_width_mm) return "The pads connect without a track.";
    } else {
        m.width = width;
        if (width == 0) return "The routed copper does not connect all pads.";
    }
    return {};
}

}  // namespace

NetBoundsReport audit_net_bounds(const KiCadPcb& pcb, const NetBoundsMap& bounds) {
    NetBoundsReport report;
    for (const auto& [net, b] : bounds) {
        NetBoundsResult row;
        row.net = net;
        Measurements m;
        try {
            row.reason = measure(pcb, net, b, m);
        } catch (const ParseError& error) {
            row.reason = error.what();
        }
        row.pad_gap_tree_mm = m.tree;
        row.passed = row.reason.empty();
        auto check = [&](const char* key, std::optional<double> value, std::optional<double> limit, bool minimum) {
            if (!limit) return;
            const bool ok = value && (minimum ? *value >= *limit : *value <= *limit);
            row.checks.push_back({key, value, *limit, ok});
            row.passed &= ok;
        };
        check("max_area_mm2", m.area, b.max_area_mm2, false);
        check("max_length_mm", m.length, b.max_length_mm, false);
        check("min_width_mm", m.width, b.min_width_mm, true);
        report.push_back(std::move(row));
    }
    return report;
}

}  // namespace kr
