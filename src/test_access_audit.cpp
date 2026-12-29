// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/test_access_audit.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "height_plan.hpp"
#include "test_fixture.hpp"
#include "kr/placement_io.hpp"

namespace kr {

TestFixtureProfile default_test_fixture_profile() {
    return {"HyperRoute ICT 100 mil",
            "EMA guide (2018) for diameter, pitch and height threshold. HyperRoute assumes both clearances.",
            "2026-12-28", 890, 2540, {{0, 500}, {5.08, 2540}}, "Both"};
}

namespace {

void validate(const TestFixtureProfile& p) {
    if (p.name.empty() || p.source.empty() || p.date.empty() ||
        !std::isfinite(p.min_diameter_um) || p.min_diameter_um <= 0 ||
        !std::isfinite(p.min_pitch_um) || p.min_pitch_um <= 0 ||
        (p.side != "Both" && p.side != "F.Cu" && p.side != "B.Cu") || !p.body_clearance_um.contains(0))
        throw std::invalid_argument("Check the fixture name, source, date, limits, side and base clearance.");
    for (const auto& [height, gap] : p.body_clearance_um)
        if (!std::isfinite(height) || height < 0 || !std::isfinite(gap) || gap < 0)
            throw std::invalid_argument("Use finite, nonnegative heights and clearances.");
    if (p.probes.empty()) return;
    for (const auto& [side, face] : p.probes) {
        if ((side != "F.Cu" && side != "B.Cu") || (side != p.side && p.side != "Both") ||
            face.type.empty() || !std::isfinite(face.tip_radius_um) || face.tip_radius_um <= 0 ||
            !std::isfinite(face.shaft_radius_um) || face.shaft_radius_um < face.tip_radius_um ||
            !std::isfinite(face.slope) || face.slope <= 0 || !std::isfinite(face.grid_um) || face.grid_um < 0 ||
            !std::isfinite(face.origin_um.x) || !std::isfinite(face.origin_um.y))
            throw std::invalid_argument("Check the probe side, type, cone radii, slope and grid.");
        for (const auto& box : face.keepouts_um)
            if (!std::isfinite(box.x0) || !std::isfinite(box.x1) || !std::isfinite(box.y0) ||
                !std::isfinite(box.y1) || box.x0 >= box.x1 || box.y0 >= box.y1)
                throw std::invalid_argument("Give each no-probe box in order from minimum to maximum.");
    }
    if (p.side == "Both" && p.probes.size() != 2)
        throw std::invalid_argument("Give one probe for each enabled side.");
}

ProbeFace read_face(const detail::JsonValue& value) {
    using Kind = detail::JsonValue::Kind;
    ProbeFace face;
    const auto number = [](const auto& v) {
        if (v.kind != Kind::Number) throw std::invalid_argument("Give a number for the probe limit.");
        return v.num_val;
    };
    for (const auto& [key, field] : value.obj_val) {
        if (key == "type") face.type = field.str_val;
        else if (key == "tip_radius_um") face.tip_radius_um = number(field);
        else if (key == "shaft_radius_um") face.shaft_radius_um = number(field);
        else if (key == "slope") face.slope = number(field);
        else if (key == "grid_um" && field.arr_val.size() == 3) {
            face.grid_um = number(field.arr_val[0]);
            if (face.grid_um <= 0) throw std::invalid_argument("Give a positive grid pitch.");
            face.origin_um = {number(field.arr_val[1]), number(field.arr_val[2])};
        } else if (key == "keepouts_um" && field.kind == Kind::Array) {
            for (const auto& entry : field.arr_val) {
                const auto& b = entry.arr_val;
                if (b.size() != 4) throw std::invalid_argument("Give four coordinates for each no-probe box.");
                face.keepouts_um.push_back({number(b[0]), number(b[1]), number(b[2]), number(b[3])});
            }
        } else throw std::invalid_argument("Check the probe field and type: " + key);
    }
    return face;
}

}  // namespace

// The native reader resolves the attribute and property. As in the assembly
// verification matrix, an explicit footprint flag takes precedence.
bool detail::fitted_for_test(const KiCadPcb& pcb, const KiCadFootprint& fp) {
    const auto flags = pcb.root.items.at(fp.top_level_index).find_all("dnp");
    if (flags.empty()) return !fp.dnp;
    const auto& flag = *flags.front();
    if (flags.size() == 1 && flag.size() <= 2) {
        if (flag.size() == 1 || flag.atom_at(1) == "yes" || flag.atom_at(1) == "true") return false;
        if (flag.atom_at(1) == "no" || flag.atom_at(1) == "false") return true;
    }
    throw std::invalid_argument("Check the DNP flag on " + fp.reference);
}

TestFixtureProfile detail::read_fixture_profile(const JsonValue& value) {
    using Kind = detail::JsonValue::Kind;
    const auto& fields = value.obj_val;
    const auto field = [&](const char* name, Kind kind) -> const detail::JsonValue& {
        const auto it = fields.find(name);
        if (it == fields.end() || it->second.kind != kind)
            throw std::invalid_argument(std::string("Check the fixture field ") + name);
        return it->second;
    };
    TestFixtureProfile p;
    p.name = field("name", Kind::String).str_val;
    p.source = field("source", Kind::String).str_val;
    p.date = field("date", Kind::String).str_val;
    p.side = field("side", Kind::String).str_val;
    p.min_diameter_um = field("min_diameter_um", Kind::Number).num_val;
    p.min_pitch_um = field("min_pitch_um", Kind::Number).num_val;
    for (const auto& rule : field("body_clearance_um", Kind::Array).arr_val) {
        const auto& pair = rule.arr_val;
        if (pair.size() != 2 || pair[0].kind != Kind::Number || pair[1].kind != Kind::Number ||
            !p.body_clearance_um.emplace(pair[0].num_val, pair[1].num_val).second)
            throw std::invalid_argument("Give one [height_mm, clearance_um] pair for each height.");
    }
    if (fields.contains("probes")) {
        const auto& probes = field("probes", Kind::Object).obj_val;
        if (probes.empty()) throw std::invalid_argument("Give at least one probe.");
        for (const auto& [side, face] : probes) p.probes.emplace(side, read_face(face));
    }
    if (fields.size() != (p.probes.empty() ? 7U : 8U)) throw std::invalid_argument("Unknown fixture field.");
    validate(p);
    return p;
}

namespace {

bool test_pad(const KiCadFootprint& fp, const KiCadSExpr* node) {
    const auto* prop = node ? node->find("property") : nullptr;
    if (prop && prop->size() > 1 && prop->atom_at(1) == "pad_prop_testpoint") return true;
    // A TP reference identifies a dedicated pad only on a single-pad footprint.
    return fp.pads.size() == 1 && (fp.library_id.starts_with("TestPoint:TestPoint_Pad") ||
           (fp.reference.starts_with("TP") && fp.reference.size() > 2 &&
            fp.reference.find_first_not_of("0123456789", 2) == std::string::npos));
}

struct Obstacle {
    const PlacementCourtyard& outline;
    bool front;
    double clearance;
    double radius;
};

std::vector<Obstacle> obstacles(const KiCadPcb& pcb, const PlacementBoard& board,
                                const PartHeights& heights, TestAccessReport& report) {
    const auto& limits = report.profile.body_clearance_um;
    double worst = 0;
    for (const auto& entry : limits) worst = std::max(worst, entry.second);
    std::vector<Obstacle> result;
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const auto& part = board.parts[i];
        const auto& fp = pcb.footprints.at(i);
        if (!detail::fitted_for_test(pcb, fp)) continue;
        // A bare test pad can have a courtyard of its own. It has no part body.
        if (fp.pads.size() == 1 &&
            (fp.pads.front().pad_type == "smd" || fp.pads.front().pad_type == "connect") &&
            test_pad(fp, pcb.root.items.at(part.top_level_index).find("pad"))) continue;
        const auto& height = heights.parts.at(i).mm;
        if (!height) report.unknown_height.push_back(part.reference);
        const auto& outline = part.body_world.empty() ? part.active_courtyard() : part.body_world;
        if (outline.empty()) {
            report.missing_body_outline.push_back(part.reference);
            continue;
        }
        double clearance = worst;
        if (height) {
            clearance = limits.at(0);
            for (const auto& [above, gap] : limits)
                if (*height > above) clearance = gap;
        }
        const bool front = part.side == PlacementSide::Front;
        double radius = 0;
        const auto& probes = report.profile.probes;
        if (const auto it = probes.find(front ? "F.Cu" : "B.Cu"); it != probes.end()) {
            // The body is a vertical extrusion. The widest section that can touch it
            // is at its top, or at the cylindrical shaft if the cone ends lower.
            const auto& face = it->second;
            radius = face.shaft_radius_um;
            if (height) radius = std::min(radius, face.tip_radius_um + *height * 1000 * face.slope);
        }
        result.push_back({outline, front, clearance, radius});
    }
    return result;
}

bool blocked(const ProbeTarget& target, const std::vector<Obstacle>& bodies) {
    for (const auto& body : bodies) {
        if (body.front != (target.side == "F.Cu") ||
            !body.outline.bbox_um.inflated(std::max(body.clearance, body.radius)).contains(target.position_um)) continue;
        for (const auto& shape : body.outline.shapes_world) {
            const double gap = dist_point_shape(target.position_um, shape);
            if (gap <= body.radius || gap < body.clearance) return true;
        }
    }
    return false;
}

double margin_um(const KiCadSExpr* node, std::string_view key, double inherited) {
    const auto* margin = node ? node->find(key) : nullptr;
    return margin ? 1000 * margin->number_at(1) : inherited;
}

bool mask_open(const KiCadSExpr& layers, bool front) {
    for (std::size_t i = 1; i < layers.size(); ++i) {
        const auto& layer = layers.atom_at(i);
        if (layer == "*.Mask" || layer == "F&B.Mask" || layer == (front ? "F.Mask" : "B.Mask"))
            return true;
    }
    return false;
}

using Candidates = std::map<std::string, std::deque<ProbeTarget>>;

void collect(const KiCadPcb& pcb, const std::vector<Obstacle>& bodies, Candidates& choices,
             const std::set<std::string>& do_not_probe, TestAccessReport& report) {
    const double global = margin_um(pcb.root.find("setup"), "pad_to_mask_clearance", 0);
    const auto consider = [&](const std::string& net, ProbeTarget target, bool unknown, double margin,
                              double drill) {
        auto& row = report.nets[net];
        if (do_not_probe.contains(net)) {
            row.do_not_probe = true;
            return;
        }
        if (unknown) {
            row.unknown_mask.push_back(target);
            return;
        }
        // Positive mask expansion cannot increase the copper diameter.
        target.diameter_um += 2 * std::min(0.0, margin);
        if (!(target.diameter_um >= report.profile.min_diameter_um && target.diameter_um > drill)) return;
        if (!report.profile.probes.empty()) {
            const auto& face = report.profile.probes.at(target.side);
            if (target.diameter_um < 2 * face.tip_radius_um) return;
            const auto offset = target.position_um - face.origin_um;
            const auto off = [&](double d) { return std::abs(std::remainder(d, face.grid_um)) > 1e-6; };
            if (face.grid_um > 0 && (off(offset.x) || off(offset.y))) {
                row.off_grid.push_back(std::move(target));
                return;
            }
            for (const auto& box : face.keepouts_um) {
                if (!box.inflated(face.tip_radius_um).contains(target.position_um)) continue;
                row.in_keepout.push_back(std::move(target));
                return;
            }
        }
        if (blocked(target, bodies)) {
            if (!report.profile.probes.empty()) row.shadowed.push_back(std::move(target));
            return;
        }
        choices[net].push_back(std::move(target));
    };
    for (bool front : {true, false}) {
        const std::string side = front ? "F.Cu" : "B.Cu";
        if (report.profile.side != "Both" && report.profile.side != side) continue;
        for (const auto& fp : pcb.footprints) {
            const auto& node = pcb.root.items.at(fp.top_level_index);
            auto pads = node.find_all("pad");
            // Match the board reader, which skips incomplete pad records.
            std::erase_if(pads, [](const auto* pad) { return pad->size() < 4; });
            const double inherited = margin_um(&node, "solder_mask_margin", global);
            for (std::size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& pad = fp.pads[i];
                if (pad.net_name.empty() || (pad.has_layer_list && !pad.on_layer(side))) continue;
                const auto* raw = i < pads.size() ? pads[i] : nullptr;
                const bool pin = pad.pad_type == "thru_hole";
                if (!pin && !((pad.pad_type == "smd" || pad.pad_type == "connect") && test_pad(fp, raw)))
                    continue;
                const auto* layers = raw ? raw->find("layers") : nullptr;
                if (layers && !mask_open(*layers, front)) continue;
                const auto* remove = raw ? raw->find("remove_unused_layers") : nullptr;
                const auto* keep = raw ? raw->find("keep_end_layers") : nullptr;
                const bool keep_ends = pin && keep && keep->size() >= 2 && keep->atom_at(1) == "yes";
                const bool unknown = !layers || raw->find("padstack") ||
                    (remove && !keep_ends && (remove->size() < 2 || remove->atom_at(1) != "no")) ||
                    (pad.pad_shape != "rect" && pad.pad_shape != "circle" &&
                     pad.pad_shape != "oval" && pad.pad_shape != "roundrect");
                const Vec2 center = pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg);
                consider(pad.net_name, {pin ? ProbeKind::ThroughHolePin : ProbeKind::TestPad,
                         fp.reference + "." + pad.pad_number, center, side, std::min(pad.size_um.x, pad.size_um.y)},
                         unknown, margin_um(raw, "solder_mask_margin", inherited),
                         std::max(pad.drill_size_um.x, pad.drill_size_um.y));
            }
        }
        for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
            const auto& via = pcb.vias[i];
            if (via.net_name.empty() || !via.spans_layer(side)) continue;
            const auto p = pcb.effective_protection(via);
            const auto tent = front ? p.tent_front : p.tent_back;
            const auto cover = front ? p.cover_front : p.cover_back;
            if (tent == ViaFeature::Yes || cover == ViaFeature::Yes) continue;
            const bool unknown = tent != ViaFeature::No || cover != ViaFeature::No ||
                !via.padstack_raw.empty() || (via.remove_unused_layers && !via.keep_end_layers);
            const auto& node = pcb.root.items.at(via.top_level_index);
            consider(via.net_name, {ProbeKind::Via, via.uuid.empty() ? "via#" + std::to_string(i) : via.uuid,
                     via.position_um, side, via.size_um}, unknown, margin_um(&node, "solder_mask_margin", global),
                     via.drill_um);
        }
    }
}

void select_targets(Candidates& choices, TestAccessReport& report) {
    std::vector<std::string> order;
    for (auto& [name, targets] : choices) {
        order.push_back(name);
        std::sort(targets.begin(), targets.end(), [](const ProbeTarget& a, const ProbeTarget& b) {
            return std::tie(a.kind, a.position_um.x, a.position_um.y, a.side, a.id) <
                   std::tie(b.kind, b.position_um.x, b.position_um.y, b.side, b.id);
        });
    }
    std::stable_sort(order.begin(), order.end(), [&](const auto& a, const auto& b) {
        return choices.at(a).size() < choices.at(b).size();
    });
    std::vector<Vec2> selected;
    for (bool spares : {false, true}) {
        for (const auto& name : order) {
            auto& row = report.nets.at(name);
            auto& targets = choices.at(name);
            while (!targets.empty()) {
                auto next = std::move(targets.front());
                targets.pop_front();
                const bool conflict = std::any_of(selected.begin(), selected.end(), [&](Vec2 other) {
                    return norm(next.position_um - other) < report.profile.min_pitch_um;
                });
                if (conflict) {
                    row.pitch_conflicts.push_back(std::move(next));
                } else {
                    selected.push_back(next.position_um);
                    row.targets.push_back(std::move(next));
                    if (!spares) break;
                }
            }
        }
    }
}

}  // namespace

TestAccessOptions parse_test_access_options(std::string_view text) {
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
    if (root.kind != Kind::Object) throw std::invalid_argument("Give a JSON object for test access.");
    TestAccessOptions options;
    for (const auto& [key, value] : root.obj_val) {
        if (key == "profile") {
            options.profile = detail::read_fixture_profile(value);
        } else if (key == "heights") {
            options.heights = detail::read_height_plan(value);
        } else if (key == "do_not_probe" && value.kind == Kind::Array) {
            for (const auto& name : value.arr_val) {
                if (name.str_val.empty()) throw std::invalid_argument("Give a nonempty net name.");
                options.do_not_probe.insert(name.str_val);
            }
        } else {
            throw std::invalid_argument("Check the test access field and type: " + key);
        }
    }
    return options;
}

std::size_t TestAccessReport::nets_with_access() const {
    return std::count_if(nets.begin(), nets.end(), [](const auto& row) { return !row.second.targets.empty(); });
}

TestAccessReport audit_test_access(const KiCadPcb& pcb, const TestFixtureProfile& profile,
                                   const std::set<std::string>& do_not_probe, const HeightPlan& heights) {
    validate(profile);
    TestAccessReport report;
    report.profile = profile;
    for (const auto& net : pcb.nets)
        if (!net.name.empty()) report.nets[net.name].do_not_probe = do_not_probe.contains(net.name);
    const auto board = extract_placement_board(pcb);
    const auto bodies = obstacles(pcb, board, resolve_part_heights(pcb, board, heights), report);
    Candidates choices;
    collect(pcb, bodies, choices, do_not_probe, report);
    select_targets(choices, report);
    for (const auto& [name, row] : report.nets)
        if (!row.do_not_probe && row.targets.empty()) report.no_access.push_back(name);
    return report;
}

}  // namespace kr
