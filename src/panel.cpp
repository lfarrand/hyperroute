// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/panel.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "board_shapes.hpp"
#include "kr/board.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"

namespace kr {
namespace {

std::string label(const char* type, std::size_t index) {
    return std::string(type) + "[" + std::to_string(index) + "]";
}

bool valid_area(const Box& b) {
    return b.x0 < b.x1 && b.y0 < b.y1 && b.x0 >= -kMaxLengthUm && b.y0 >= -kMaxLengthUm &&
           b.x1 <= kMaxLengthUm && b.y1 <= kMaxLengthUm;
}

Box y_up(const Box& b) {
    return {b.x0, -b.y1, b.x1, -b.y0};
}

Shape rectangle(const Box& b) {
    return Shape::rect(b.x0, b.y0, b.x1, b.y1);
}

}  // namespace

std::vector<PanelKeepout> panel_keepouts(const PanelProfile& profile) {
    std::vector<PanelKeepout> result;
    const auto add = [&](const std::string& feature, Box b, double copper, double parts, bool line) {
        const bool valid = line ? (b.x0 == b.x1) != (b.y0 == b.y1) : valid_area(b);
        const PanelKeepout area{feature, b.inflated(copper), b.inflated(parts)};
        if (b.empty() || !valid || !valid_length_um(copper) || !valid_length_um(parts) ||
            !valid_area(area.copper_um) || !valid_area(area.parts_um)) {
            throw std::invalid_argument("Invalid panel dimensions for " + feature);
        }
        result.push_back(area);
    };
    if (const auto* score = std::get_if<PanelVScore>(&profile.separation)) {
        for (std::size_t i = 0; i < score->lines_um.size(); ++i)
            add(label("v_score", i), score->lines_um[i], score->copper_gap_um, score->part_gap_um, true);
    } else if (const auto* disc = std::get_if<PanelCuttingDisc>(&profile.separation)) {
        for (std::size_t i = 0; i < disc->lines_um.size(); ++i)
            add(label("cutting_disc", i), disc->lines_um[i], disc->copper_gap_um, disc->part_gap_um, true);
    } else {
        const auto& tabs = std::get<PanelTabs>(profile.separation);
        for (std::size_t i = 0; i < tabs.tabs_um.size(); ++i)
            add(label("tab", i), tabs.tabs_um[i], tabs.copper_gap_um, tabs.part_gap_um, false);
    }
    if (result.empty()) throw std::invalid_argument("The panel needs at least one score line or tab");
    for (std::size_t i = 0; i < profile.rails_um.size(); ++i)
        add(label("rail", i), profile.rails_um[i], 0, 0, false);
    for (std::size_t i = 0; i < profile.neighbours_um.size(); ++i)
        add(label("neighbour", i), profile.neighbours_um[i], 0, 0, false);
    for (std::size_t i = 0; i < profile.fiducials.size(); ++i) {
        const auto& [p, r] = profile.fiducials[i];
        add(label("fiducial", i), {p.x - r, p.y - r, p.x + r, p.y + r}, 0, 0, false);
    }
    return result;
}

void add_panel_keepouts(PlacerBoard& board, const PanelProfile& profile) {
    for (const auto& k : panel_keepouts(profile)) {
        board.keepouts.push_back(PlacerKeepout::from_box(k.feature + " body", y_up(k.parts_um),
                                                        PlacerKeepoutKind::PanelBody));
        board.keepouts.push_back(PlacerKeepout::from_box(k.feature + " copper", y_up(k.copper_um),
                                                        PlacerKeepoutKind::PanelCopper));
    }
}

void add_panel_keepouts(Board& board, const PanelProfile& profile) {
    for (const auto& k : panel_keepouts(profile)) {
        Keepout obstacle;
        obstacle.name = k.feature;
        obstacle.shape = rectangle(y_up(k.copper_um));
        board.keepouts.push_back(std::move(obstacle));
    }
}

PanelAuditReport audit_panel(const KiCadPcb& pcb, const PanelProfile& profile) {
    PanelAuditReport report;
    const auto keepouts = panel_keepouts(profile);
    // One finding for each object and feature, even if several pieces touch.
    const auto check = [&](const char* kind, const std::string& object, const std::vector<Shape>& shapes,
                           bool body = false) {
        if (shapes.empty()) {
            report.unchecked.push_back(body ? "body " + object : object);
            return;
        }
        for (const auto& k : keepouts) {
            const Shape area = rectangle(body ? k.parts_um : k.copper_um);
            if (std::any_of(shapes.begin(), shapes.end(), [&](const Shape& s) {
                    return dist_shape_shape(s, area) <= kZeroGap;
                })) {
                report.conflicts.push_back({k.feature, object, kind});
            }
        }
    };
    for (const auto& part : extract_placement_board(pcb).parts) {
        const bool use_body = !part.body_world.empty();
        const auto& drawing = use_body ? part.body_world : part.active_courtyard();
        const char* kind = use_body ? "body" : "courtyard";
        // An open outline has no reliable interior. Its bounds include every stroke,
        // even when a closed mark has supplied a separate shape.
        const Box& b = drawing.bbox_um;
        if (!drawing.open_polylines_world.empty() && b.x0 < b.x1 && b.y0 < b.y1) {
            check(kind, part.reference, {rectangle(b)}, true);
        } else {
            check(kind, part.reference, drawing.shapes_world, true);
        }
    }
    const auto drawings = [&](const KiCadSExpr& record, const KiCadFootprint* fp) {
        for (std::size_t i = 0; i < record.items.size(); ++i) {
            const auto& item = record.items[i];
            const auto& name = item.head();
            if (!item.is_list || name == "footprint" || name == "module" || name == "via" ||
                name == "segment" || name == "arc" || name == "pad" || name == "zone" ||
                !detail::on_copper_layer(item)) continue;
            const auto id = (fp ? fp->reference + " " : "") + label(name.c_str(), i);
            std::vector<Shape> shapes;
            if (!detail::copper_graphic_shapes(item, fp, shapes) && !shapes.empty())
                report.unchecked.push_back(id);
            check("graphic", id, shapes);
        }
    };
    drawings(pcb.root, nullptr);
    const auto pads = detail::exact_pad_geometry(pcb);
    for (const auto& fp : pcb.footprints) {
        std::vector<const KiCadSExpr*> records;
        if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()) {
            const auto& record = pcb.root.items[fp.top_level_index];
            drawings(record, &fp);
            records = record.find_all("pad");
        } else {
            report.unchecked.push_back("body " + fp.reference);
        }
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& pad = fp.pads[i];
            if (pad.pad_type == "np_thru_hole" || (pad.has_layer_list && pad.copper_layers.empty())) continue;
            const auto& geom = pads.at(&pad);
            const auto id = fp.reference + "." + pad.pad_number + " " + label("pad", i);
            if ((geom.unverified || (i < records.size() && records[i]->find("padstack"))) &&
                !geom.shapes.empty()) report.unchecked.push_back(id);
            check("pad", id, geom.shapes);
        }
    }
    for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
        const auto& s = pcb.segments[i];
        check("track", label("segment", i), {Shape::capsule(s.start_um, s.end_um, s.width_um / 2)});
    }
    for (std::size_t i = 0; i < pcb.arcs.size(); ++i) {
        std::vector<Shape> pieces;
        for (const auto& s : pcb.arcs[i].chords(true))
            pieces.push_back(Shape::capsule(s.start_um, s.end_um, s.width_um / 2));
        check("arc", label("arc", i), pieces);
    }
    for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
        const auto& v = pcb.vias[i];
        if (!v.padstack_raw.empty()) report.unchecked.push_back(label("via", i) + " padstack");
        check("via", label("via", i), {Shape::circle(v.position_um, v.size_um / 2)});
    }
    for (std::size_t i = 0; i < pcb.zones.size(); ++i) {
        const auto& z = pcb.zones[i];
        if (z.is_keepout) continue;
        std::vector<Shape> fills;
        for (const auto& f : z.filled_polygons) {
            if (f.pts_um.size() >= 3) fills.push_back(Shape::polygon(f.pts_um));
        }
        check("zone", label("zone", i), fills);
    }
    return report;
}

}  // namespace kr
