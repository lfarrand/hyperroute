// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "copper_rings.hpp"

#include <algorithm>
#include <set>

namespace kr::detail {
namespace {

using Names = std::vector<std::string>;

bool contains(const Names& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

struct Land {
    DensityRing row;
    const KiCadSExpr* node = nullptr;
    Shape hole;
    std::vector<Shape> copper;
    Box bounds;
    bool masked = false;
    bool end = false;
    bool removable = false;
    bool keep_ends = false;
    bool ends_only = false;
    std::optional<bool> zone;
};

bool read_modes(Land& land, const Names& layers) {
    if (!land.node) return false;
    const auto& node = *land.node;
    const auto* at = node.find("at");
    if (!at || at->size() < 3) return false;
    for (auto key : {"remove_unused_layers", "keep_end_layers", "start_end_only",
                     "zone_layer_connections", "padstack", "layers", "net", "at", "size", "drill"})
        if (node.find_all(key).size() > 1) return false;
    auto flag = [&](const char* key, bool& value) {
        const auto* field = node.find(key);
        if (!field) return true;
        if (field->size() != 2) return false;
        const auto& token = field->items[1].atom;
        value = token == "yes";
        return value || token == "no";
    };
    if (!flag("remove_unused_layers", land.removable) || !flag("keep_end_layers", land.keep_ends) ||
        !flag("start_end_only", land.ends_only) || (land.removable && land.ends_only)) return false;
    if (const auto* zones = node.find("zone_layer_connections")) {
        land.zone = false;
        for (std::size_t i = 1; i < zones->size(); ++i) {
            const auto& name = zones->items[i].atom;
            if (!contains(layers, name)) return false;
            if (name == land.row.layer) land.zone = true;
        }
    }
    return true;
}

// Use a local copy. The board and its obstacle geometry stay the same.
bool layer_shape(const Land& land, const Names& layers, KiCadPad& pad) {
    const auto* stack = land.node->find("padstack");
    if (!stack) return true;
    const auto* mode = stack->find("mode");
    if (!mode || mode->size() != 2 || stack->find_all("mode").size() != 1) return false;
    const auto& type = mode->items[1].atom;
    if (type == "normal") return stack->size() == 2;
    if (type != "custom" && type != "front_inner_back") return false;
    const auto& layer = land.row.layer;
    const bool grouped = type == "front_inner_back";
    const auto key = grouped && layer != layers.front() && layer != layers.back() ? "Inner" : layer;
    std::set<std::string> seen;
    for (std::size_t i = 1; i < stack->size(); ++i) {
        const auto& item = stack->items[i];
        if (&item == mode) continue;
        if (item.head() != "layer" || item.size() < 2) return false;
        const auto& name = item.items[1].atom;
        if (!seen.insert(name).second || (grouped ? name != "Inner" && name != layers.back()
                                                : !contains(layers, name))) return false;
        if (name != key) continue;
        const auto* size = item.find("size");
        const bool via = land.row.kind == "via";
        if (!size || size->size() != (via ? 2u : 3u) || item.find_all("size").size() != 1) return false;
        const auto* shape = item.find("shape");
        if (shape) {
            if (via || shape->size() != 2 || item.find_all("shape").size() != 1) return false;
            pad.pad_shape = shape->items[1].atom;
        }
        for (std::size_t j = 2; j < item.size(); ++j) {
            const auto& field = item.items[j].head();
            if (field != "size" && field != "shape" && field != "zone_connect") return false;
        }
        try {
            pad.size_um.x = size->number_at(1) * 1000;
            pad.size_um.y = via ? pad.size_um.x : size->number_at(2) * 1000;
        } catch (const ParseError&) {
            return false;
        }
    }
    return true;
}

void geometry(Land& land, const Names& layers, const Names& span, KiCadPad pad) {
    auto& row = land.row;
    row.uuid = pad.uuid;
    row.net = pad.net_name;
    row.x_um = pad.position_um.x;
    row.y_um = pad.position_um.y;
    row.drill_width_um = pad.drill_size_um.x;
    row.drill_height_um = pad.drill_size_um.y;
    if (!row.cause.empty()) return;
    const auto hole = pad.hole_shape_world();
    const auto* drill = land.node ? land.node->find("drill") : nullptr;
    if (!hole || row.drill_width_um <= 0 || row.drill_height_um <= 0 ||
        (pad.drill_is_oval && (!drill || drill->size() < 4))) {
        row.cause = "invalid_drill";
        return;
    }
    land.hole = *hole;
    row.barrel = true;
    if (!read_modes(land, span)) {
        row.cause = "invalid_layer_flags";
        return;
    }
    if (!layer_shape(land, layers, pad)) {
        row.cause = "unsupported_padstack";
        return;
    }
    const auto size = pad.size_um;
    const auto& shape = pad.pad_shape;
    if (!(size.x > row.drill_width_um && size.y > row.drill_height_um) ||
        pad.drill_offset_um.x != 0 || pad.drill_offset_um.y != 0 || land.node->find("chamfer") ||
        (shape == "circle" && size.x != size.y)) {
        row.cause = "invalid_land";
        return;
    }
    if (shape == "roundrect" && pad.roundrect_rratio && *pad.roundrect_rratio <= 0.5) {
        const double radius = std::min(size.x, size.y) * *pad.roundrect_rratio;
        if (radius == 0) land.copper.push_back(pad.copper_shape_world());
        else append_rounded_rect_shapes(pad.position_um, size, radius, pad.rotation_deg, land.copper);
    } else if (shape == "circle" || shape == "oval" || shape == "rect") {
        land.copper.push_back(pad.copper_shape_world());
    } else {
        row.cause = "unsupported_land";
        return;
    }
    for (const auto& shape_part : land.copper) land.bounds.add(shape_part.bbox());
}

bool overlaps(const Box& a, const Box& b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

bool meets(const Land& land, const Shape& shape) {
    return std::any_of(land.copper.begin(), land.copper.end(),
                       [&](const auto& s) { return shapes_connect(s, shape); });
}

struct LayerContacts {
    std::vector<std::pair<const KiCadFilledPolygon*, Shape>> fills;
    std::vector<Shape> surface;
};

void resolve(Land& land, const KiCadPcb& pcb, const std::vector<Land>& lands,
             const LayerContacts& contacts, const std::string& contact_issue) {
    auto& row = land.row;
    if (!row.cause.empty()) return;
    auto result = [&](const char* status, const char* cause) {
        row.status = status;
        row.cause = cause;
    };
    if (!contact_issue.empty()) {
        row.cause = contact_issue;
        return;
    }
    if (land.masked) return result("remove", "pad_layer_mask");
    const bool fixed = !land.removable && !land.ends_only;
    if (!fixed && row.net.empty()) return result("unknown", "missing_net");

    // KiCad checks a track against the barrel when the ring is optional.
    // A zone uses the land and the saved layer connection after refill.
    bool track = false, arc = false, zone = false;
    for (const auto& s : pcb.segments) {
        if (s.layer != row.layer) continue;
        const auto trace = Shape::capsule(s.start_um, s.end_um, s.width_um / 2);
        if (!overlaps(land.bounds, trace.bbox())) continue;
        if (s.net_name != row.net && meets(land, trace)) return result("unknown", "track_conflict");
        if (s.net_name == row.net && shapes_connect(land.hole, trace)) track = true;
    }
    for (const auto& a : pcb.arcs) {
        if (a.layer != row.layer) continue;
        if (a.net_name != row.net) {
            for (const auto& shape : land.copper)
                if (a.distance_to_shape_um(shape) <= a.width_um / 2) return result("unknown", "arc_conflict");
        } else if (a.distance_to_shape_um(land.hole) < a.width_um / 2 - kZeroGap) arc = true;
    }
    if (fixed) return result("keep", "fixed");
    for (const auto& other : lands) {
        if (&other == &land || !overlaps(land.bounds, other.bounds)) continue;
        for (const auto& shape : other.copper)
            if (meets(land, shape)) return result("unknown", "overlapping_lands");
    }
    for (const auto& shape : contacts.surface)
        if (overlaps(land.bounds, shape.bbox()) && meets(land, shape)) return result("unknown", "pad_contact");
    for (const auto& [fill, shape] : contacts.fills) {
        if (!overlaps(land.bounds, fill->bbox_um) || !meets(land, shape)) continue;
        if (fill->net_name != row.net) return result("unknown", "zone_conflict");
        zone = true;
    }
    if (land.end && (land.keep_ends || land.ends_only)) {
        if (land.zone.value_or(false) && !zone) return result("unknown", "zone_flag_conflict");
        return result("keep", "end_layer");
    }
    if ((land.zone && *land.zone != zone) || (land.ends_only && zone))
        return result("unknown", "zone_flag_conflict");
    if (land.ends_only) return result("remove", "start_end_only");
    if (track) return result("keep", "track");
    if (arc) return result("keep", "arc");
    if (zone) return result("keep", "zone");
    result("remove", "no_contact");
}

}  // namespace

LayerRings density_rings(const KiCadPcb& pcb, const Names& layers, const std::string& layer,
                         const std::string& contact_issue, std::vector<DensityRing>& report) {
    std::vector<Land> lands;
    LayerContacts contacts;
    for (const auto& v : pcb.vias) {
        auto& land = lands.emplace_back();
        auto& row = land.row;
        row.kind = "via";
        row.layer = layer;
        if (v.top_level_index && v.top_level_index < pcb.root.size()) land.node = &pcb.root.items[v.top_level_index];
        auto a = std::find(layers.begin(), layers.end(), v.start_layer);
        auto b = std::find(layers.begin(), layers.end(), v.end_layer);
        if (a > b) std::swap(a, b);
        const auto* span = land.node ? land.node->find("layers") : nullptr;
        if (b == layers.end() || a == b || !span || span->size() != 3 || land.node->find("backdrill") ||
            !v.backdrill_start_layer.empty() || !v.backdrill_end_layer.empty() ||
            (v.via_type == "micro" && b != a + 1) ||
            (v.via_type == "through" && (a != layers.begin() || b + 1 != layers.end())) ||
            !std::equal(a, b + 1, v.span_layers.begin(), v.span_layers.end())) {
            row.cause = "unknown_span";
        } else if (!v.spans_layer(layer)) {
            row.barrel = false;
            row.status = "outside_span";
            row.cause = "outside_span";
        }
        land.end = layer == v.start_layer || layer == v.end_layer;
        land.removable = v.remove_unused_layers;
        land.keep_ends = v.keep_end_layers;
        KiCadPad pad;
        pad.uuid = v.uuid;
        pad.net_name = v.net_name;
        pad.position_um = v.position_um;
        pad.size_um = {v.size_um, v.size_um};
        pad.drill_size_um = {v.drill_um, v.drill_um};
        pad.pad_shape = "circle";
        geometry(land, layers, v.span_layers, pad);
    }
    for (const auto& fp : pcb.footprints) {
        const auto nodes = fp.top_level_index && fp.top_level_index < pcb.root.size()
            ? pcb.root.items[fp.top_level_index].find_all("pad") : std::vector<const KiCadSExpr*>{};
        for (const auto& pad : fp.pads) {
            if (pad.pad_type != "thru_hole") {
                if (pad.pad_type != "np_thru_hole" && pad.on_layer(layer))
                    contacts.surface.push_back(pad.copper_shape_world());
                continue;
            }
            auto& land = lands.emplace_back();
            land.row.layer = layer;
            land.row.kind = "pad";
            land.end = layer == layers.front() || layer == layers.back();
            for (const auto* n : nodes)
                if (n->byte_start == pad.byte_start) land.node = n;
            if (!pad.has_layer_list || pad.copper_layers.empty() ||
                std::any_of(pad.copper_layers.begin(), pad.copper_layers.end(),
                            [&](const auto& name) { return !contains(layers, name); }))
                land.row.cause = "unknown_span";
            geometry(land, layers, layers, pad);
            land.masked = !pad.on_layer(layer);
        }
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || !z.on_layer(layer)) continue;
        for (const auto& fill : z.filled_polygons)
            if (fill.layer == layer) contacts.fills.emplace_back(&fill, Shape::polygon(fill.pts_um));
    }
    LayerRings out;
    for (auto& land : lands) resolve(land, pcb, lands, contacts, contact_issue);
    std::sort(lands.begin(), lands.end(), [](const Land& a, const Land& b) { return a.row < b.row; });
    for (const auto& land : lands) {
        const auto& row = land.row;
        if (row.barrel.value_or(false)) out.drills.push_back(land.hole);
        if (row.status == "unknown") out.issue = "Unknown copper ring on " + layer + ". See the ring report.";
        if (row.status == "keep") out.kept.insert(out.kept.end(), land.copper.begin(), land.copper.end());
        if (row.status == "remove")
            for (const auto& shape : land.copper) out.removed.emplace_back(report.size(), shape);
        report.push_back(row);
    }
    return out;
}

}  // namespace kr::detail
