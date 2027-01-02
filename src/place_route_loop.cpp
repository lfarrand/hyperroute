// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/place_route_loop.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "kr/decoupling_placement.hpp"
#include "native_plan.hpp"
#include "kr/layout_match.hpp"
#include "kr/dru_rules.hpp"
#include "kr/floorplan_check.hpp"
#include "kr/thermal_validation.hpp"
#include "kr/via_spans.hpp"
#include "obstacles.hpp"

namespace kr {

PlacementTrial run_placement_trial(const Board& board, const RouterOptions& options, long long budget) {
    if (budget <= 0 || options.max_iterations <= 0 || !std::isfinite(options.grid_um) || options.grid_um <= 0)
        throw std::invalid_argument("The trial needs a positive pitch, pass count and expansion limit.");

    // The router checks the expansion limit between searches. Use one thread per
    // candidate so that the same search always reaches the limit first.
    RouterOptions opt;
    opt.grid_um = options.grid_um;
    opt.edge_clearance_um = options.edge_clearance_um;
    opt.min_clearance_um = options.min_clearance_um;
    opt.hole_clearance_um = options.hole_clearance_um;
    opt.hole_to_hole_um = options.hole_to_hole_um;
    opt.max_iterations = options.max_iterations;
    opt.stall_iterations = 0;
    opt.max_expansions = budget;
    opt.threads = 1;
    opt.profile_nets = true;
    opt.checkpoint = true;
    opt.cleanup = false;
    PlacementTrial trial;
    opt.on_checkpoint = [&](const RouteResult& snap, const std::string& stage, int pass) {
        if (stage.starts_with("negotiate ")) {
            trial.passes = pass;
            trial.failed_connections = snap.connections - snap.connections_routed;
        }
    };
    bool stop = false;
    opt.progress = [&](const Progress& p) {
        if (p.phase == "endgame") stop = true;
    };
    opt.cancel_poll_ms = 0;
    opt.cancel = [&] { return stop; };
    const auto result = route_board(board, opt);
    if (result.grid_um != opt.grid_um)
        throw std::runtime_error("The router could not use the specified trial pitch.");
    if (!trial.passes) trial.failed_connections = result.connections - result.connections_routed;
    const auto last = "negotiate " + std::to_string(trial.passes);
    for (const auto& phase : result.phases) {
        if (phase.name != last) continue;
        for (const auto& conflict : phase.conflicts) trial.contested_cells += conflict.vertices;
    }
    trial.expansions = result.expansions;
    trial.budget_reached = result.expansions >= budget;
    return trial;
}

namespace {

constexpr double kEps = 1e-9;

// ---------------------------------------------------------------------------
// Deterministic locale-independent JSON & formatting helpers
// ---------------------------------------------------------------------------

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

// Keep small positive loads distinct from a specified zero in the heat budget.
std::string fmt_watts(double watts) {
    if (!std::isfinite(watts)) return "null";
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(std::numeric_limits<double>::max_digits10) << watts;
    return os.str();
}

std::string fmt_num(double v, int prec = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(prec) << v;
    std::string s = os.str();
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0" || s.empty()) s = "0";
    return s;
}

// ---------------------------------------------------------------------------
// Coordinate frame conversion helpers: KiCad Y-down <-> Board/Placer Y-up
// ---------------------------------------------------------------------------

Vec2 flip_y(Vec2 p) { return {p.x, -p.y}; }

std::vector<Vec2> flip_poly_y(const std::vector<Vec2>& poly) {
    std::vector<Vec2> out;
    out.reserve(poly.size());
    for (const Vec2& p : poly) out.push_back(flip_y(p));
    if (out.size() >= 3) std::reverse(out.begin(), out.end());
    return out;
}

Box flip_box_y(const Box& b) {
    if (b.empty()) return {};
    return {b.x0, -b.y1, b.x1, -b.y0};
}

Shape flip_shape_y(const Shape& s) {
    Shape out;
    out.kind = s.kind;
    out.a = flip_y(s.a);
    out.b = flip_y(s.b);
    out.r = s.r;
    if (s.kind == Shape::Kind::Polygon) {
        out.pts = flip_poly_y(s.pts);
    }
    out.holes.reserve(s.holes.size());
    for (const Shape& h : s.holes) {
        out.holes.push_back(flip_shape_y(h));
    }
    return out;
}

// Use one outline per pad. Separate bars and disks can report one short several times.
// The intersections of adjacent tangents enclose the copper. The largest excess is
// r * (sec(pi/256) - 1), less than 0.038 um for a 500 um corner radius.
Shape verifier_pad_shape(const KiCadPad& pad, const KiCadSExpr& node) {
    const auto* ratio = node.find("roundrect_rratio");
    const double fraction = ratio && ratio->size() == 2 ? ratio->number_at(1) : -1;
    if (node.byte_start != pad.byte_start || node.find("padstack") || node.find("chamfer") ||
        !(fraction >= 0 && fraction <= 0.5) || !(pad.size_um.x > 0 && pad.size_um.y > 0))
        throw std::invalid_argument("Unsupported rounded pad " + pad.footprint_ref + "." + pad.pad_number);
    if (fraction == 0) return pad.copper_shape_world();
    if (fraction == 0.5) {
        auto oval = pad;
        oval.pad_shape = "oval";
        return oval.copper_shape_world();
    }

    constexpr int steps = 64;
    constexpr double angle = std::numbers::pi / (2 * steps);
    const double r = fraction * std::min(pad.size_um.x, pad.size_um.y);
    const double radius = r / std::cos(angle / 2);
    const double x = pad.size_um.x / 2 - r;
    const double y = pad.size_um.y / 2 - r;
    std::vector<Vec2> vertices;
    vertices.reserve(4 * steps);
    for (const Vec2 center : {Vec2{x, y}, Vec2{-x, y}, Vec2{-x, -y}, Vec2{x, -y}}) {
        for (int i = 0; i < steps; ++i) {
            const double a = (static_cast<double>(vertices.size()) + 0.5) * angle;
            const Vec2 offset = center + Vec2{std::cos(a), std::sin(a)} * radius;
            vertices.push_back(pad.position_um + rotate(pad.drill_offset_um + offset, -pad.rotation_deg));
        }
    }
    return Shape::polygon(std::move(vertices));
}

// KiCad board-frame inverse rotation (CW on screen) for extracting footprint-local
// courtyard boxes from world-space courtyard polygons/bboxes.
Vec2 kicad_unrotate_point(Vec2 p, double deg) {
    constexpr double kPi = 3.14159265358979323846;
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    // Forward kicad_rotate_point is {x*c + y*s, -x*s + y*c}; inverse is transpose.
    return {p.x * c - p.y * s, p.x * s + p.y * c};
}

Box compute_local_courtyard_yup(const PlacementPart& part) {
    const PlacementCourtyard& cy = part.active_courtyard();
    const Vec2 origin_k{part.x_um, part.y_um};
    Box local_k;

    auto add_world_k = [&](Vec2 wk) {
        const Vec2 rel = kicad_unrotate_point(wk - origin_k, part.angle_deg);
        local_k.add(rel);
    };

    if (!cy.polygons_world.empty()) {
        for (const auto& ring : cy.polygons_world) {
            for (const Vec2& pt : ring) add_world_k(pt);
        }
    } else if (!cy.bbox_um.empty()) {
        add_world_k({cy.bbox_um.x0, cy.bbox_um.y0});
        add_world_k({cy.bbox_um.x1, cy.bbox_um.y0});
        add_world_k({cy.bbox_um.x1, cy.bbox_um.y1});
        add_world_k({cy.bbox_um.x0, cy.bbox_um.y1});
    } else if (!part.pads.empty()) {
        for (const auto& pad : part.pads) {
            const double hx = std::max(100.0, pad.size_um.x * 0.5) + 250.0;
            const double hy = std::max(100.0, pad.size_um.y * 0.5) + 250.0;
            local_k.add(Vec2{pad.local_position_um.x - hx, pad.local_position_um.y - hy});
            local_k.add(Vec2{pad.local_position_um.x + hx, pad.local_position_um.y + hy});
        }
    } else {
        local_k = {-500.0, -500.0, 500.0, 500.0};
    }

    // Ensure non-degenerate positive courtyard size.
    if (local_k.empty() || (local_k.x1 - local_k.x0) < 100.0 || (local_k.y1 - local_k.y0) < 100.0) {
        const double cx = local_k.empty() ? 0.0 : 0.5 * (local_k.x0 + local_k.x1);
        const double cy_c = local_k.empty() ? 0.0 : 0.5 * (local_k.y0 + local_k.y1);
        local_k.add(Vec2{cx - 500.0, cy_c - 500.0});
        local_k.add(Vec2{cx + 500.0, cy_c + 500.0});
    }

    // Map KiCad local (x, y) to PlacerBoard local (Y-up; mirror x if already on Back so
    // PlacerBoard's Back mirror_x reproduces the exact KiCad world pose).
    Box local_yup;
    const Vec2 corners[4] = {
        {local_k.x0, local_k.y0},
        {local_k.x1, local_k.y0},
        {local_k.x1, local_k.y1},
        {local_k.x0, local_k.y1},
    };
    for (const Vec2& c : corners) {
        const double lx = (part.side == PlacementSide::Back) ? -c.x : c.x;
        const double ly = -c.y;
        local_yup.add(Vec2{lx, ly});
    }
    return local_yup;
}

PlacerMode to_placer_mode(PlacementMode mode) {
    switch (mode) {
        case PlacementMode::Off: return PlacerMode::Off;
        case PlacementMode::Missing: return PlacerMode::Missing;
        case PlacementMode::All: return PlacerMode::All;
    }
    return PlacerMode::Off;
}

double resolve_via_drill_um(const ViaPadstack& vp) {
    if (vp.drill > 0.0 && std::isfinite(vp.drill)) return vp.drill;
    return std::min(vp.diameter * 0.75, std::max(150.0, vp.diameter * 0.5));
}

double compute_total_route_length_mm(const RouteResult& res) {
    double total_um = 0.0;
    for (const auto& nr : res.nets) {
        for (const auto& w : nr.wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                total_um += norm(w.pts[k + 1] - w.pts[k]);
            }
        }
    }
    return total_um / 1000.0;
}

int compute_total_route_vias(const RouteResult& res) {
    int vias = 0;
    for (const auto& nr : res.nets) {
        vias += static_cast<int>(nr.vias.size());
    }
    return vias;
}

// Compute effective board-level rules from KiCadDesignRules and fallback defaults.
struct ResolvedBoardDesignRules {
    double default_width_um = 250.0;
    double default_clearance_um = 200.0;
    double default_via_dia_um = 600.0;
    double default_via_drill_um = 300.0;
    double edge_clearance_um = 500.0;
    double hole_clearance_um = 250.0;
    double hole_to_hole_um = 250.0;
};

ResolvedBoardDesignRules resolve_board_design_rules(
    const KiCadDesignRules* rules,
    double fallback_width_um,
    double fallback_clearance_um,
    double fallback_via_dia_um,
    double fallback_via_drill_um) {
    ResolvedBoardDesignRules out;
    out.default_width_um = fallback_width_um;
    out.default_clearance_um = fallback_clearance_um;
    out.default_via_dia_um = fallback_via_dia_um;
    out.default_via_drill_um = fallback_via_drill_um;
    if (!rules) return out;

    if (const auto* def_nc = rules->find_net_class("Default")) {
        if (def_nc->track_width_um && *def_nc->track_width_um > 0.0) {
            out.default_width_um = *def_nc->track_width_um;
        }
        if (def_nc->clearance_um && *def_nc->clearance_um > 0.0) {
            out.default_clearance_um = *def_nc->clearance_um;
        }
        if (def_nc->via_diameter_um && *def_nc->via_diameter_um > 0.0) {
            out.default_via_dia_um = *def_nc->via_diameter_um;
        }
        if (def_nc->via_drill_um && *def_nc->via_drill_um > 0.0) {
            out.default_via_drill_um = *def_nc->via_drill_um;
        }
    }
    if (rules->board_rules.min_track_width_um && *rules->board_rules.min_track_width_um > 0.0) {
        out.default_width_um = std::max(out.default_width_um, *rules->board_rules.min_track_width_um);
    }
    if (rules->board_rules.min_clearance_um && *rules->board_rules.min_clearance_um > 0.0) {
        out.default_clearance_um = std::max(out.default_clearance_um, *rules->board_rules.min_clearance_um);
    }
    if (rules->board_rules.min_via_diameter_um && *rules->board_rules.min_via_diameter_um > 0.0) {
        out.default_via_dia_um = std::max(out.default_via_dia_um, *rules->board_rules.min_via_diameter_um);
    }
    if (rules->board_rules.min_via_drill_um && *rules->board_rules.min_via_drill_um > 0.0) {
        out.default_via_drill_um = std::max(out.default_via_drill_um, *rules->board_rules.min_via_drill_um);
    }
    if (rules->board_rules.min_copper_edge_clearance_um &&
        *rules->board_rules.min_copper_edge_clearance_um >= 0.0) {
        out.edge_clearance_um = *rules->board_rules.min_copper_edge_clearance_um;
    }
    if (rules->board_rules.min_hole_clearance_um && *rules->board_rules.min_hole_clearance_um >= 0.0) {
        out.hole_clearance_um = *rules->board_rules.min_hole_clearance_um;
    }
    if (rules->board_rules.min_hole_to_hole_um && *rules->board_rules.min_hole_to_hole_um >= 0.0) {
        out.hole_to_hole_um = *rules->board_rules.min_hole_to_hole_um;
    }
    return out;
}

struct PlacementIdentityTable {
    std::vector<std::string> keys;
    std::vector<std::string> labels;
    std::map<std::string, std::size_t> key_to_idx;
    std::map<std::string, std::vector<std::size_t>> ref_to_indices;
    std::map<std::string, std::vector<std::size_t>> uuid_to_indices;
    std::vector<std::string> identity_notes;

    PartMatch resolve(std::string_view selector) const {
        PartMatch out;
        if (selector.empty()) return out;
        const std::string key(selector);
        if (const auto uit = uuid_to_indices.find(key); uit != uuid_to_indices.end()) {
            if (uit->second.size() == 1) {
                out.kind = PartMatchKind::Unique;
                out.index = uit->second[0];
                out.matches = uit->second;
                out.match_uuids = {keys[out.index]};
                return out;
            }
            if (uit->second.size() > 1) {
                out.kind = PartMatchKind::Ambiguous;
                out.matches = uit->second;
                for (std::size_t idx : uit->second) out.match_uuids.push_back(keys[idx]);
                return out;
            }
        }
        if (const auto kit = key_to_idx.find(key); kit != key_to_idx.end()) {
            out.kind = PartMatchKind::Unique;
            out.index = kit->second;
            out.matches = {kit->second};
            out.match_uuids = {keys[kit->second]};
            return out;
        }
        if (const auto rit = ref_to_indices.find(key); rit != ref_to_indices.end()) {
            if (rit->second.size() == 1) {
                out.kind = PartMatchKind::Unique;
                out.index = rit->second[0];
                out.matches = rit->second;
                out.match_uuids = {keys[out.index]};
                return out;
            }
            if (rit->second.size() > 1) {
                out.kind = PartMatchKind::Ambiguous;
                out.matches = rit->second;
                for (std::size_t idx : rit->second) out.match_uuids.push_back(keys[idx]);
                return out;
            }
        }
        return out;
    }
};

PlacementIdentityTable build_placement_identities(const PlacementBoard& placement) {
    PlacementIdentityTable table;
    const std::size_t n = placement.parts.size();
    table.keys.resize(n);
    table.labels.resize(n);

    std::map<std::string, std::size_t> uuid_counts;
    std::map<std::string, std::size_t> ref_counts;
    for (const auto& p : placement.parts) {
        if (!p.uuid.empty()) ++uuid_counts[p.uuid];
        if (!p.reference.empty()) ++ref_counts[p.reference];
    }

    std::map<std::string, std::size_t> ref_occ;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& p = placement.parts[i];
        const bool unique_uuid = !p.uuid.empty() && uuid_counts[p.uuid] == 1;
        const std::size_t occ = ++ref_occ[p.reference];
        if (unique_uuid) {
            table.keys[i] = p.uuid;
        } else {
            const std::string label = p.reference.empty() ? "<empty>" : p.reference;
            std::string base = "fallback:" + label + "#" + std::to_string(occ);
            while (uuid_counts.count(base) > 0 || table.key_to_idx.count(base) > 0) base += "_";
            table.keys[i] = std::move(base);
            if (p.uuid.empty()) {
                table.identity_notes.push_back(
                    "Part '" + label + "' (file order " + std::to_string(i + 1) +
                    ") has no UUID; using fallback key '" + table.keys[i] +
                    "' from reference and file order.");
            } else {
                table.identity_notes.push_back(
                    "Part '" + label + "' (file order " + std::to_string(i + 1) +
                    ") shares duplicate UUID '" + p.uuid + "'; using fallback key '" + table.keys[i] +
                    "' from reference and file order.");
            }
        }
        const bool shared_or_empty = p.reference.empty() || ref_counts[p.reference] > 1;
        if (!shared_or_empty) {
            table.labels[i] = p.reference;
        } else if (!p.reference.empty()) {
            table.labels[i] = p.reference + " [" + table.keys[i] + "]";
        } else {
            table.labels[i] = table.keys[i];
        }
        table.key_to_idx[table.keys[i]] = i;
        if (!p.reference.empty()) table.ref_to_indices[p.reference].push_back(i);
        if (!p.uuid.empty()) table.uuid_to_indices[p.uuid].push_back(i);
    }

    auto sort_by_key = [&](std::vector<std::size_t>& indices) {
        std::sort(indices.begin(), indices.end(), [&](std::size_t a, std::size_t b) {
            if (table.keys[a] != table.keys[b]) return table.keys[a] < table.keys[b];
            return a < b;
        });
    };
    for (auto& [r, vec] : table.ref_to_indices) sort_by_key(vec);
    for (auto& [u, vec] : table.uuid_to_indices) sort_by_key(vec);
    return table;
}

std::string extract_pin_spec_part(std::string_view pin_spec) {
    const std::size_t sep = pin_spec.find_first_of(".:-");
    if (sep == std::string_view::npos) return std::string(pin_spec);
    return std::string(pin_spec.substr(0, sep));
}

void append_unique_note(std::vector<std::string>& dst, const std::string& msg) {
    if (msg.empty()) return;
    if (std::find(dst.begin(), dst.end(), msg) == dst.end()) dst.push_back(msg);
}

// Convert user FloorplanSpec into Item 47 InferFloorplanHint so region inference
// respects user-declared functional blocks.
InferFloorplanHint to_infer_floorplan_hint(const FloorplanSpec& fp, const PlacementBoard& placement) {
    InferFloorplanHint hint;
    const PlacementIdentityTable ids = build_placement_identities(placement);
    for (const auto& blk : fp.blocks) {
        InferFloorplanBlockHint bh;
        bh.block_name = blk.name;
        // A KiCad rule area specifies a location. The circuit still determines the electrical domain.
        if (!blk.from_rule_area) bh.domain_label = blk.domain;
        for (const auto& r : blk.refs) {
            const PartMatch m = ids.resolve(r);
            if (m.kind == PartMatchKind::Unique && !placement.parts[m.index].reference.empty()) {
                bh.member_refs.push_back(placement.parts[m.index].reference);
            }
        }
        // A block that uses a glob, a sheet, a group or a class has the same members as in the placer.
        FloorplanBlock no_refs = blk;
        no_refs.refs.clear();
        for (const auto& part : placement.parts) {
            if (!part.reference.empty() &&
                floorplan_block_selects(no_refs, part.reference, part.sheetname, part.group_names,
                                        part.component_classes)) {
                bh.member_refs.push_back(part.reference);
            }
        }
        hint.blocks.push_back(std::move(bh));
    }
    for (const auto& ka : fp.keep_away) {
        hint.keep_away.push_back({ka.block_a, ka.block_b, ka.min_distance_um / 1000.0, "floorplan"});
    }
    for (const auto& adj : fp.adjacency) {
        hint.adjacency.push_back({adj.block_a, adj.block_b, adj.weight, "floorplan"});
    }
    return hint;
}

// Merge discovered soft functional-region rules into a copy of the caller's FloorplanSpec
// without modifying or conflicting with user blocks or hard fences, and without inferring a
// second block for any part already covered by a block in `user_fp` (plan item 347).
FloorplanSpec merge_region_rules_into_floorplan(
    const FloorplanSpec& user_fp,
    const RegionInferReport& region_report,
    const PlacementIdentityTable& ids,
    const PlacementBoard* placement = nullptr) {
    FloorplanSpec merged = user_fp;
    std::set<std::string> existing_block_names;
    std::set<std::string> covered_refs;
    for (const auto& b : merged.blocks) {
        existing_block_names.insert(b.name);
        for (const auto& r : b.refs) covered_refs.insert(r);
        if (placement != nullptr) {
            for (const auto& part : placement->parts) {
                if (!part.reference.empty() &&
                    floorplan_block_selects(b, part.reference, part.sheetname, part.group_names)) {
                    covered_refs.insert(part.reference);
                }
            }
        }
    }

    std::map<std::string, std::string> region_to_block;
    for (const auto& reg : region_report.regions) {
        std::vector<std::string> unique_refs;
        unique_refs.reserve(reg.member_refs.size());
        for (const auto& r : reg.member_refs) {
            if (ids.resolve(r).kind == PartMatchKind::Unique) {
                unique_refs.push_back(r);
            }
        }
        if (unique_refs.size() < 2) continue;
        std::string bname = reg.name;
        if (existing_block_names.count(bname)) {
            region_to_block[reg.name] = bname;
            continue;
        }
        std::vector<std::string> uncovered;
        uncovered.reserve(unique_refs.size());
        for (const auto& r : unique_refs) {
            if (!covered_refs.count(r)) uncovered.push_back(r);
        }
        if (uncovered.size() < 2) continue;
        FloorplanBlock blk;
        blk.name = "__kr_reg_" + reg.name;
        while (existing_block_names.count(blk.name)) blk.name += "_";
        blk.domain = reg.domain_label.empty() ? region_kind_name(reg.kind) : reg.domain_label;
        blk.refs = std::move(uncovered);
        blk.cohesion_weight = 1.0;
        for (const auto& coh : region_report.placement_rules.region_cohesion) {
            if (coh.region_name == reg.name) {
                blk.cohesion_weight = std::max(0.1, coh.cohesion_weight);
                break;
            }
        }
        existing_block_names.insert(blk.name);
        region_to_block[reg.name] = blk.name;
        merged.blocks.push_back(std::move(blk));
    }

    for (const auto& ka : region_report.placement_rules.keep_away) {
        if (ka.from_floorplan || ka.min_separation_mm <= 0.0) continue;
        const auto ita = region_to_block.find(ka.region_a);
        const auto itb = region_to_block.find(ka.region_b);
        if (ita == region_to_block.end() || itb == region_to_block.end()) continue;
        if (ita->second == itb->second) continue;
        FloorplanKeepAway fka;
        fka.block_a = ita->second;
        fka.block_b = itb->second;
        fka.min_distance_um = ka.min_separation_mm * 1000.0;
        fka.weight = std::max(0.5, ka.penalty_weight);
        fka.hard = false;
        merged.keep_away.push_back(std::move(fka));
    }

    for (const auto& adj : region_report.placement_rules.adjacency) {
        if (adj.from_floorplan || adj.weight <= 0.0) continue;
        const auto ita = region_to_block.find(adj.region_a);
        const auto itb = region_to_block.find(adj.region_b);
        if (ita == region_to_block.end() || itb == region_to_block.end()) continue;
        if (ita->second == itb->second) continue;
        FloorplanAdjacency fadj;
        fadj.block_a = ita->second;
        fadj.block_b = itb->second;
        fadj.weight = adj.weight;
        merged.adjacency.push_back(std::move(fadj));
    }
    return merged;
}

// Measure the same courtyard boxes as the keep_away objective. Keep disabled
// and single-part pairs in the report even when no force went into the placer.
void report_region_gaps(PlacerSpacingReport& spacing, const PlaceRouteLoopOptions& options,
                        const RegionInferReport& regions, const PlacerBoard& board,
                        const PlacerReport& placement) {
    const auto& opt = options.region_infer_options;
    const RegionInferOptions defaults;
    std::map<RegionGap, std::size_t> index;
    auto setting = [&](RegionGap gap, const char* name, double RegionInferOptions::*field) {
        const double mm = opt.*field;
        if (!std::isfinite(mm) || mm < 0) throw std::invalid_argument("Invalid region distance");
        const bool specified = opt.explicit_gaps.contains(gap) || mm != defaults.*field;
        index.emplace(gap, spacing.region_settings.size());
        spacing.region_settings.push_back({name, mm, specified ? "option" : "engineering_assumption"});
    };
    setting(RegionGap::SwitchingAnalog, "switching_analog", &RegionInferOptions::switching_to_analog_keep_away_mm);
    setting(RegionGap::LinearAnalog, "linear_analog", &RegionInferOptions::linear_power_to_analog_keep_away_mm);
    setting(RegionGap::SwitchingClock, "switching_clock", &RegionInferOptions::switching_to_clock_keep_away_mm);
    setting(RegionGap::DigitalAnalog, "digital_analog", &RegionInferOptions::high_speed_digital_to_analog_keep_away_mm);

    if (regions.placement_rules.keep_away.empty() && regions.placement_rules.disabled_keep_away.empty()) return;
    // Validation and feasibility errors can return the input board without a placement.
    const auto& unplaced = placement.unplaced_parts;
    const bool aborted = !placement.error.empty() && unplaced.empty();
    using Members = std::vector<const PlacerPart*>;
    std::map<std::string, Members> by_ref, members;
    std::set<std::string> incomplete;
    const std::set<std::string> missing(unplaced.begin(), unplaced.end());
    for (const auto& part : board.parts) by_ref[part.ref].push_back(&part);
    std::set<std::string> multi;
    for (const auto& reg : regions.regions) {
        if (reg.member_refs.size() >= 2) multi.insert(reg.name);
        auto& group = members[reg.name];
        for (const auto& ref : reg.member_refs) {
            const auto it = by_ref.find(ref);
            if (it == by_ref.end()) incomplete.insert(reg.name);
            else group.insert(group.end(), it->second.begin(), it->second.end());
        }
    }
    // A selector can put the same part in more than one explicit block.
    for (const auto& block : options.floorplan.blocks) {
        auto& group = members[block.name];
        group.clear();
        for (const auto& part : board.parts) {
            if (floorplan_block_selects(block, part.ref, part.sheet_name, part.group_names,
                                        part.component_classes)) {
                group.push_back(&part);
            }
        }
    }
    for (const auto& [name, group] : members) {
        for (const auto* part : group) {
            if (missing.contains(part->ref)) incomplete.insert(name);
        }
    }
    auto measure = [&](const RegionKeepAwayRule& rule) {
        const auto* s = rule.gap ? &spacing.region_settings.at(index.at(*rule.gap)) : nullptr;
        const auto& a = rule.region_a;
        const auto& b = rule.region_b;
        const bool applied = !aborted && (rule.from_floorplan ||
            (rule.min_separation_mm > 0 && multi.contains(a) && multi.contains(b)));
        RegionGapResult pair{a, b, s ? s->name : "", !s || rule.from_floorplan ? "floorplan" : s->source,
                             rule.min_separation_mm, std::nullopt, applied};
        if (!aborted && !incomplete.contains(a) && !incomplete.contains(b)) {
            double nearest = std::numeric_limits<double>::infinity();
            for (const auto* pa : members[a]) {
                for (const auto* pb : members[b]) {
                    if (pa != pb) nearest = std::min(nearest, placer_courtyard_gap_um(*pa, *pb));
                }
            }
            if (std::isfinite(nearest)) pair.actual_mm = nearest / 1000.0;
        }
        spacing.region_pairs.push_back(std::move(pair));
    };
    for (const auto& rule : regions.placement_rules.keep_away) measure(rule);
    for (const auto& rule : regions.placement_rules.disabled_keep_away) measure(rule);
}

// Compute source and sink PadRef lists for one net given a NetCurrentSpec and optional
// CurrentInferReport, deterministically picking farthest pads for net-level specs.
void resolve_net_source_sink_pads(
    const Board& board,
    int net_idx,
    const NetCurrentSpec& spec,
    const CurrentInferReport* infer_report,
    std::vector<PadRef>& source_pads,
    std::vector<PadRef>& load_pads) {
    source_pads.clear();
    load_pads.clear();
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return;
    const Net& bn = board.nets[static_cast<std::size_t>(net_idx)];
    if (bn.pads.size() < 2) return;

    // 1. Explicit connection endpoints on NetCurrentSpec.
    if (!spec.from_pin.empty() && !spec.to_pin.empty()) {
        const int fpi = match_pad_on_net(board, net_idx, spec.from_pin);
        const int tpi = match_pad_on_net(board, net_idx, spec.to_pin);
        if (fpi >= 0 && tpi >= 0 && fpi != tpi) {
            source_pads.push_back({board.pads[static_cast<std::size_t>(fpi)].ref,
                                   board.pads[static_cast<std::size_t>(fpi)].pin});
            load_pads.push_back({board.pads[static_cast<std::size_t>(tpi)].ref,
                                 board.pads[static_cast<std::size_t>(tpi)].pin});
            return;
        }
    }

    // 2. Circuit-inferred source/sink roles from CurrentInferReport if available.
    if (infer_report != nullptr) {
        std::vector<PadRef> inf_src;
        std::vector<PadRef> inf_dst;
        for (const auto& pb : infer_report->pad_bounds) {
            if (pb.net_name != bn.name) continue;
            if (pb.role == InferPadCurrentRole::Source) {
                inf_src.push_back({pb.part_ref, pb.pad_number});
            } else if (pb.role == InferPadCurrentRole::Sink ||
                       pb.role == InferPadCurrentRole::GroundReturn) {
                inf_dst.push_back({pb.part_ref, pb.pad_number});
            }
        }
        auto sort_dedup = [](std::vector<PadRef>& v) {
            std::sort(v.begin(), v.end(), [](const PadRef& a, const PadRef& b) {
                if (a.ref != b.ref) return a.ref < b.ref;
                return a.pin < b.pin;
            });
            v.erase(std::unique(v.begin(), v.end(), [](const PadRef& a, const PadRef& b) {
                        return a.ref == b.ref && a.pin == b.pin;
                    }),
                    v.end());
        };
        sort_dedup(inf_src);
        sort_dedup(inf_dst);
        if (!inf_src.empty() && !inf_dst.empty()) {
            source_pads = std::move(inf_src);
            load_pads = std::move(inf_dst);
            return;
        }
    }

    // 3. Deterministic farthest pair of on-board pads on the net (canonical tie-breaking).
    std::vector<int> pads = bn.pads;
    std::sort(pads.begin(), pads.end(), [&](int a, int b) {
        const auto& pa = board.pads[static_cast<std::size_t>(a)];
        const auto& pb = board.pads[static_cast<std::size_t>(b)];
        if (pa.ref != pb.ref) return pa.ref < pb.ref;
        if (pa.pin != pb.pin) return pa.pin < pb.pin;
        return a < b;
    });

    double best_d2 = -1.0;
    int best_a = pads[0];
    int best_b = pads[1];
    for (std::size_t i = 0; i < pads.size(); ++i) {
        const auto& pa = board.pads[static_cast<std::size_t>(pads[i])];
        for (std::size_t j = i + 1; j < pads.size(); ++j) {
            const auto& pb = board.pads[static_cast<std::size_t>(pads[j])];
            const Vec2 d = pb.pos - pa.pos;
            const double d2 = d.x * d.x + d.y * d.y;
            if (d2 > best_d2 + 1e-6) {
                best_d2 = d2;
                best_a = pads[i];
                best_b = pads[j];
            }
        }
    }
    source_pads.push_back({board.pads[static_cast<std::size_t>(best_a)].ref,
                           board.pads[static_cast<std::size_t>(best_a)].pin});
    load_pads.push_back({board.pads[static_cast<std::size_t>(best_b)].ref,
                         board.pads[static_cast<std::size_t>(best_b)].pin});
}

// Compute canonical merged NetCurrentSpec list from Item 44 inference and explicit overrides.
std::vector<NetCurrentSpec> merge_net_currents(
    const CurrentInferReport* infer_report,
    const std::vector<NetCurrentSpec>& explicit_specs,
    double default_delta_t_c,
    double default_ambient_c) {
    struct SpecKey {
        std::string net;
        std::string from_pin;
        std::string to_pin;
        bool operator<(const SpecKey& o) const {
            if (net != o.net) return net < o.net;
            if (from_pin != o.from_pin) return from_pin < o.from_pin;
            return to_pin < o.to_pin;
        }
    };
    std::map<SpecKey, NetCurrentSpec> merged;

    if (infer_report != nullptr) {
        const auto inferred = infer_report->to_net_current_specs(default_delta_t_c, default_ambient_c);
        for (const auto& s : inferred) {
            if (s.current_a > 0.0 && std::isfinite(s.current_a)) {
                merged[{s.net, s.from_pin, s.to_pin}] = s;
            }
        }
    }
    // Explicit overrides take precedence.
    for (const auto& s : explicit_specs) {
        if (s.net.empty() || !(s.current_a > 0.0) || !std::isfinite(s.current_a)) continue;
        NetCurrentSpec copy = s;
        if (copy.temp_rise_c <= 0.0) copy.temp_rise_c = default_delta_t_c;
        if (!std::isfinite(copy.ambient_temp_c)) copy.ambient_temp_c = default_ambient_c;
        merged[{copy.net, copy.from_pin, copy.to_pin}] = std::move(copy);
    }

    std::vector<NetCurrentSpec> out;
    out.reserve(merged.size());
    for (auto& [k, v] : merged) out.push_back(std::move(v));
    return out;
}

}  // namespace

std::vector<ThermalPartSpec> merge_part_thermal_specs(
    const KiCadPcb& pcb,
    const PlacementBoard& placement,
    const PartDataCache* cache,
    const CurrentInferReport* infer_report,
    const std::vector<ThermalPartSpec>& explicit_specs,
    double ambient_c,
    PlaceRouteLoopAssumptions& assumptions) {
    assumptions.operating_power.clear();
    auto& provenance_summary = assumptions.part_data_provenance;
    const PlacementIdentityTable ids = build_placement_identities(placement);

    // Key loads and specs by unique part key (UUID or fallback) so parts sharing a reference
    // never overwrite each other.
    std::map<std::string, PowerInputs> loads;
    std::map<std::string, std::string> key_to_ref;
    for (std::size_t i = 0; i < placement.parts.size(); ++i) {
        const auto& part = placement.parts[i];
        const std::string& key = ids.keys[i];
        key_to_ref[key] = part.reference;
        if (!part.reference.empty() || !part.operating_power.fields.empty() || part.operating_power.dnp) {
            loads[key].footprint = part.operating_power;
        }
    }
    std::map<std::string, ThermalPartSpec> by_key;
    std::set<std::string> prov_sources;

    auto resolve_thermal_target = [&](const std::string& selector, const std::string& explicit_uuid,
                                      const char* source_label, std::string& out_key,
                                      std::string& out_ref) -> bool {
        if (!explicit_uuid.empty()) {
            const PartMatch m = ids.resolve(explicit_uuid);
            if (m.kind == PartMatchKind::Unique) {
                out_key = ids.keys[m.index];
                out_ref = placement.parts[m.index].reference;
                return true;
            }
            if (m.kind == PartMatchKind::Ambiguous) {
                append_unique_note(
                    assumptions.ambiguous_rules,
                    std::string(source_label) + " for shared UUID '" + explicit_uuid +
                        "' is ambiguous and applied to no part; conflicting UUIDs: " +
                        format_uuid_list(m.match_uuids));
                return false;
            }
        }
        const PartMatch m = ids.resolve(selector);
        if (m.kind == PartMatchKind::Ambiguous) {
            append_unique_note(
                assumptions.ambiguous_rules,
                std::string(source_label) + " for shared reference '" + selector +
                    "' is ambiguous and applied to no part; conflicting UUIDs: " +
                    format_uuid_list(m.match_uuids));
            return false;
        }
        if (m.kind == PartMatchKind::Unique) {
            out_key = ids.keys[m.index];
            out_ref = placement.parts[m.index].reference;
            return true;
        }
        // Not found on board: preserve legacy pass-through keyed by selector when non-empty.
        if (selector.empty()) return false;
        out_key = "unresolved:" + selector;
        out_ref = selector;
        key_to_ref[out_key] = selector;
        return true;
    };

    // 1. Optional offline PartDataCache ratings (Item 43).
    if (cache != nullptr && !cache->empty()) {
        const auto queries = extract_board_part_queries(pcb);
        for (const auto& q : queries) {
            const PartThermalElectricalRecord* rec = cache->peek(q);
            if (!rec || rec->not_found) continue;
            for (const auto& ref : q.references) {
                std::string key, rlabel;
                if (!resolve_thermal_target(ref, "", "Thermal part-data rating", key, rlabel)) continue;
                ThermalPartSpec& sp = by_key[key];
                sp.ref = rlabel;
                sp.uuid = key;
                if (rec->max_power_w.is_usable_as_max_bound() && *rec->max_power_w.value > 0.0) {
                    loads[key].rating_w = *rec->max_power_w.value;
                }
                if (rec->theta_jb_c_per_w.has_value() && *rec->theta_jb_c_per_w.value > 0)
                    sp.package.theta_jb_c_per_w = rec->theta_jb_c_per_w.value;
                if (rec->theta_jc_c_per_w.has_value() && *rec->theta_jc_c_per_w.value > 0)
                    sp.package.theta_jc_c_per_w = rec->theta_jc_c_per_w.value;
                if (rec->t_j_max_c.is_usable_as_max_bound())
                    sp.package.t_j_max_c = rec->t_j_max_c.value;
                if (rec->t_case_max_c.is_usable_as_max_bound()) {
                    sp.temp_limit_c = *rec->t_case_max_c.value;
                } else if (rec->t_ambient_max_c.is_usable_as_max_bound()) {
                    sp.temp_limit_c = *rec->t_ambient_max_c.value;
                } else if (!sp.package.theta_jb_c_per_w && rec->t_j_max_c.is_usable_as_max_bound()) {
                    sp.temp_limit_c = *rec->t_j_max_c.value;
                }
                if (rec->theta_ja_c_per_w.has_value() && *rec->theta_ja_c_per_w.value >= 0.0) {
                    sp.theta_ja_c_per_w = *rec->theta_ja_c_per_w.value;
                }
                prov_sources.insert(rec->provenance.provider.empty() ? "part_data_cache"
                                                                     : ("cache:" + rec->provenance.provider));
            }
        }
    }

    // 2. Circuit-inferred part powers (Item 44).
    if (infer_report != nullptr) {
        for (const auto& pp : infer_report->part_powers) {
            if (pp.confidence == InferConfidenceKind::UserOverride) {
                std::string key, rlabel;
                if (!resolve_thermal_target(pp.part_ref, "", "Heat override", key, rlabel)) continue;
                loads[key].caller_w = pp.power_max_w;
                prov_sources.insert("explicit_override");
            } else if (pp.power_max_w && *pp.power_max_w > 0.0 && std::isfinite(*pp.power_max_w)) {
                const PartMatch m = ids.resolve(pp.part_ref);
                if (m.kind != PartMatchKind::Unique) continue;
                loads[ids.keys[m.index]].inferred_max_w = pp.power_max_w;
                prov_sources.insert("current_infer");
            }
        }
    }

    // 3. Explicit caller overrides.
    for (const auto& ex : explicit_specs) {
        if (ex.ref.empty() && ex.uuid.empty()) continue;
        std::string key, rlabel;
        if (!resolve_thermal_target(ex.ref, ex.uuid, "Thermal specification", key, rlabel)) continue;
        ThermalPartSpec& sp = by_key[key];
        sp.ref = rlabel;
        sp.uuid = key;
        loads[key].caller_w = ex.power_w;
        if (ex.ambient_temp_c) sp.ambient_temp_c = ex.ambient_temp_c;
        if (ex.temp_limit_c) sp.temp_limit_c = ex.temp_limit_c;
        sp.margin_c = ex.margin_c;
        if (ex.package_area_mm2) sp.package_area_mm2 = ex.package_area_mm2;
        if (ex.theta_ja_c_per_w) sp.theta_ja_c_per_w = ex.theta_ja_c_per_w;
        if (ex.package.theta_jb_c_per_w) sp.package.theta_jb_c_per_w = ex.package.theta_jb_c_per_w;
        if (ex.package.theta_jc_c_per_w) sp.package.theta_jc_c_per_w = ex.package.theta_jc_c_per_w;
        if (ex.package.t_j_max_c) sp.package.t_j_max_c = ex.package.t_j_max_c;
        sp.package.exposed_pins = ex.package.exposed_pins;
        prov_sources.insert("explicit_override");
    }

    for (std::size_t i = 0; i < placement.parts.size(); ++i) {
        const auto it = by_key.find(ids.keys[i]);
        if (it == by_key.end()) continue;
        auto& package = it->second.package;
        if (!package.theta_jb_c_per_w || !package.exposed_pins.empty()) continue;
        // A pin list cannot distinguish two pads with the same number.
        // In that case use the individual flags on the physical pads.
        std::set<std::string> numbers;
        for (const auto& pad : placement.parts[i].pads) {
            if (!numbers.insert(pad.pad_number).second) {
                package.exposed_pins.clear();
                break;
            }
            if (pad.exposed) package.exposed_pins.push_back(pad.pad_number);
        }
    }

    // Order operating_power by (ref, key) for deterministic output matching unique-ref main.
    std::vector<std::string> load_keys;
    load_keys.reserve(loads.size());
    for (const auto& [k, _] : loads) load_keys.push_back(k);
    std::sort(load_keys.begin(), load_keys.end(), [&](const std::string& a, const std::string& b) {
        const std::string& ra = key_to_ref[a];
        const std::string& rb = key_to_ref[b];
        if (ra != rb) return ra < rb;
        return a < b;
    });
    for (const std::string& key : load_keys) {
        const std::string& ref = key_to_ref[key];
        auto power = resolve_operating_power(ref, std::move(loads[key]));
        if (power.inputs.footprint.dnp) {
            by_key.erase(key);
        } else if (power.watts) {
            auto& sp = by_key[key];
            sp.ref = ref;
            sp.uuid = key;
            sp.power_w = *power.watts;
            sp.power_specified = true;
            if (power.source == "footprint") prov_sources.insert("footprint");
        }
        assumptions.operating_power.push_back(std::move(power));
    }

    // Ensure every spec has a sane ambient temperature, sorted by (ref, uuid).
    std::vector<ThermalPartSpec> out;
    out.reserve(by_key.size());
    for (auto& [key, sp] : by_key) {
        if (!sp.ambient_temp_c) sp.ambient_temp_c = ambient_c;
        if (sp.uuid.rfind("unresolved:", 0) == 0) sp.uuid.clear();
        out.push_back(std::move(sp));
    }
    std::sort(out.begin(), out.end(), [](const ThermalPartSpec& a, const ThermalPartSpec& b) {
        if (a.ref != b.ref) return a.ref < b.ref;
        return a.uuid < b.uuid;
    });

    if (prov_sources.empty()) {
        provenance_summary = "none";
    } else {
        provenance_summary.clear();
        for (const auto& s : prov_sources) {
            if (!provenance_summary.empty()) provenance_summary += "+";
            provenance_summary += s;
        }
    }
    return out;
}

std::vector<ThermalPartSpec> placement_part_thermal_specs(
    const KiCadPcb& pcb, const PlaceRouteLoopOptions& options,
    const CurrentInferReport* infer_report, std::string& provenance_summary) {
    const PlacementBoard initial_placement = extract_placement_board(pcb);
    PlaceRouteLoopAssumptions tmp_assumptions;
    auto out = merge_part_thermal_specs(
        pcb,
        initial_placement,
        options.part_data_cache,
        infer_report,
        options.part_thermal_specs,
        options.thermal_materials.ambient_c,
        tmp_assumptions);
    provenance_summary = std::move(tmp_assumptions.part_data_provenance);
    return out;
}

namespace {

std::string summarize_copper_thickness_source(const std::vector<PlaceRouteLoopLayerCopper>& layers) {
    if (layers.empty()) return "default_fallback_1oz_outer_0.5oz_inner";
    int n_stackup = 0;
    int n_fallback = 0;
    for (const auto& l : layers) {
        if (l.source == ThicknessSource::Stackup) ++n_stackup;
        else ++n_fallback;
    }
    if (n_stackup > 0 && n_fallback == 0) return "stackup";
    if (n_stackup > 0 && n_fallback > 0) return "mixed_stackup_and_default_fallback";
    return "default_fallback_1oz_outer_0.5oz_inner";
}

// Compute minimum governing width across copper layers for a net's declared current.
double compute_initial_net_width_floor_um(
    const Board& board,
    int net_idx,
    const std::vector<PlaceRouteLoopLayerCopper>& layer_coppers,
    const std::vector<NetCurrentSpec>& net_currents,
    const CurrentSizingConfig& base_sizing_cfg,
    double default_temp_rise_c,
    double max_width_um,
    bool& out_prefer_plane) {
    out_prefer_plane = false;
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return 0.0;
    const Net& bn = board.nets[static_cast<std::size_t>(net_idx)];

    double required_w = 0.0;
    double max_current = 0.0;

    // Conservatively use the thinnest copper layer available on the board so a trace routed
    // on any layer meets ampacity.
    double min_thickness_um = kDefaultOuterThicknessUm;
    bool min_is_outer = true;
    if (!layer_coppers.empty()) {
        min_thickness_um = layer_coppers[0].thickness_um;
        min_is_outer = layer_coppers[0].is_outer;
        for (const auto& lc : layer_coppers) {
            if (lc.thickness_um < min_thickness_um - 1e-9 ||
                (std::abs(lc.thickness_um - min_thickness_um) <= 1e-9 && !lc.is_outer && min_is_outer)) {
                min_thickness_um = lc.thickness_um;
                min_is_outer = lc.is_outer;
            }
        }
    }

    for (const auto& nc : net_currents) {
        if (nc.net != bn.name || !(nc.current_a > 0.0)) continue;
        CurrentSizingConfig cfg = base_sizing_cfg;
        cfg.delta_t_c = (nc.temp_rise_c > 0.0) ? nc.temp_rise_c : default_temp_rise_c;
        cfg.ambient_temp_c = nc.ambient_temp_c;
        const TraceSizingResult tsr = required_width_um(nc.current_a, min_thickness_um, min_is_outer, cfg);
        if (tsr.resolved && std::isfinite(tsr.width_um)) {
            required_w = std::max(required_w, tsr.width_um);
        }
        max_current = std::max(max_current, nc.current_a);
    }

    if (required_w <= 0.0) return 0.0;
    required_w = std::min(required_w, max_width_um);

    const WidthFloorResult wf = apply_width_floors_and_ses_ceil(
        bn.width, bn.min_width, required_w, board.units_per_um());
    const double final_w = wf.resolved ? std::min(wf.encoded_um, max_width_um) : required_w;

    PlanePreferenceInput ppi;
    ppi.max_branch_current_a = max_current;
    ppi.required_trace_width_um = final_w;
    ppi.pad_count = static_cast<int>(bn.pads.size());
    ppi.board_default_width_um = board.default_width;
    const PlanePreferenceResult ppr = should_prefer_plane(ppi);
    out_prefer_plane = ppr.resolved && ppr.prefer_plane;

    return final_w;
}

// Compute minimum copper pad dimension (um) on a net so we know whether neck-down is needed
// when a power trace is wider than a fine-pitch pad.
double compute_net_min_pad_span_um(const Board& board, int net_idx) {
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return 0.0;
    double min_span = std::numeric_limits<double>::infinity();
    for (int pi : board.nets[static_cast<std::size_t>(net_idx)].pads) {
        if (pi < 0 || static_cast<std::size_t>(pi) >= board.pads.size()) continue;
        for (const auto& cs : board.pads[static_cast<std::size_t>(pi)].copper) {
            const Box bb = cs.shape.bbox();
            if (bb.empty()) continue;
            const double span = std::min(bb.x1 - bb.x0, bb.y1 - bb.y0);
            if (span > 0.0 && span < min_span) min_span = span;
        }
    }
    return std::isfinite(min_span) ? min_span : 0.0;
}

// Build ThermalPlacementCopperModel from actual routed copper so subsequent thermal
// re-placement rounds see real tracks/vias/pours instead of an unrouted fill guess.
ThermalPlacementCopperModel build_placement_copper_model_from_routed(
    const ThermalDcBoard& routed_tdc, const PlacementBoard& placement) {
    ThermalPlacementCopperModel cm;
    cm.stackup = routed_tdc.stackup;
    cm.layer_copper_fill_fraction.assign(static_cast<std::size_t>(routed_tdc.stackup.num_layers()), 0.15);
    cm.pours = routed_tdc.pours;
    cm.tracks = routed_tdc.tracks;
    cm.pads = routed_tdc.pads;
    for (const auto& part : placement.parts) {
        cm.pad_poses[part.reference] = {{part.x_um, -part.y_um}, part.angle_deg,
                                        part.side == PlacementSide::Back};
    }
    cm.vias = routed_tdc.vias;
    cm.fixed_temps = routed_tdc.fixed_temps;
    return cm;
}

// Helper to build a baseline metrics snapshot from a completed PlaceRouteLoopResult.
PlaceRouteLoopBaselineMetrics metrics_from_loop_result(
    std::string_view label,
    const PlaceRouteLoopResult& res) {
    PlaceRouteLoopBaselineMetrics m;
    m.label = std::string(label);
    m.available = (res.verdict != LoopVerdict::InvalidInput) && !res.rounds.empty();
    if (!m.available) return m;
    const auto& last = res.rounds.back();
    m.legal_placement = last.placement_legal;
    m.verifier_violations = last.verifier_violations;
    m.connections = last.connections;
    m.connections_routed = last.connections_routed;
    m.connections_off_board = last.connections_off_board;
    m.vias = last.vias;
    m.total_length_mm = last.total_length_mm;
    m.hpwl_mm = last.hpwl_mm;
    m.max_part_rise_c = last.max_solved_rise_c;
    double max_t = res.assumptions.ambient_c;
    int part_fails = 0;
    for (const auto& pt : last.part_thermals) {
        if (pt.solved_temp_c > max_t) max_t = pt.solved_temp_c;
        if (!pt.passed) ++part_fails;
    }
    m.max_part_temp_c = max_t;
    m.copper_current_failures = last.copper_checks.failed_count;
    m.part_thermal_failures = part_fails;
    m.expansions = last.expansions;
    return m;
}

void append_baseline_json(std::ostringstream& os, const PlaceRouteLoopBaselineMetrics& m) {
    os << "{"
       << "\"label\":\"" << json_escape(m.label) << "\","
       << "\"available\":" << (m.available ? "true" : "false") << ","
       << "\"legal_placement\":" << (m.legal_placement ? "true" : "false") << ","
       << "\"verifier_violations\":" << m.verifier_violations << ","
       << "\"connections\":" << m.connections << ","
       << "\"connections_routed\":" << m.connections_routed << ","
       << "\"connections_off_board\":" << m.connections_off_board << ","
       << "\"vias\":" << m.vias << ","
       << "\"total_length_mm\":" << fmt_num(m.total_length_mm, 4) << ","
       << "\"hpwl_mm\":" << fmt_num(m.hpwl_mm, 4) << ","
       << "\"max_part_temp_c\":" << fmt_num(m.max_part_temp_c, 3) << ","
       << "\"max_part_rise_c\":" << fmt_num(m.max_part_rise_c, 3) << ","
       << "\"copper_current_failures\":" << m.copper_current_failures << ","
       << "\"part_thermal_failures\":" << m.part_thermal_failures << ","
       << "\"expansions\":" << m.expansions
       << "}";
}

}  // namespace

// ---------------------------------------------------------------------------
// Enum string helpers
// ---------------------------------------------------------------------------

const char* loop_verdict_name(LoopVerdict verdict) {
    switch (verdict) {
        case LoopVerdict::Converged: return "converged";
        case LoopVerdict::Uncorrectable: return "uncorrectable";
        case LoopVerdict::InvalidInput: return "invalid_input";
    }
    return "uncorrectable";
}

const char* unmet_requirement_kind_name(UnmetRequirementKind kind) {
    switch (kind) {
        case UnmetRequirementKind::CopperCurrent: return "copper_current";
        case UnmetRequirementKind::DrcViolation: return "drc_violation";
        case UnmetRequirementKind::Floorplan: return "floorplan";
        case UnmetRequirementKind::PartThermal: return "part_thermal";
        case UnmetRequirementKind::PlacementLegality: return "placement_legality";
        case UnmetRequirementKind::ThermalDcSolver: return "thermal_dc_solver";
        case UnmetRequirementKind::UnroutedConnection: return "unrouted_connection";
    }
    return "copper_current";
}

const char* correction_action_name(CorrectionAction action) {
    switch (action) {
        case CorrectionAction::None: return "none";
        case CorrectionAction::WidenAndReroute: return "widen_and_reroute";
        case CorrectionAction::RePlaceThermal: return "replace_thermal";
        case CorrectionAction::WidenAndRePlace: return "widen_and_replace";
        case CorrectionAction::StitchViasAndReroute: return "stitch_vias_and_reroute";
    }
    return "none";
}

// ---------------------------------------------------------------------------
// Board / Copper / Thermal bridge implementations
// ---------------------------------------------------------------------------

PlacerBoard build_placer_board_from_placement(
    const PlacementBoard& placement,
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules,
    const RegionInferReport* regions) {
    PlacerBoard out;
    out.name = pcb.generator.empty() ? "board" : pcb.generator;
    out.from_kicad_pcb = true;

    // Choose the largest outer outline polygon (Y-down -> Y-up).
    if (!placement.outlines.empty()) {
        std::size_t best_idx = 0;
        double best_area = -1.0;
        for (std::size_t i = 0; i < placement.outlines.size(); ++i) {
            const auto& poly = placement.outlines[i];
            if (poly.size() < 3) continue;
            double a2 = 0.0;
            for (std::size_t k = 0; k < poly.size(); ++k) {
                const Vec2& p0 = poly[k];
                const Vec2& p1 = poly[(k + 1) % poly.size()];
                a2 += p0.x * p1.y - p1.x * p0.y;
            }
            const double area = std::abs(0.5 * a2);
            if (area > best_area) {
                best_area = area;
                best_idx = i;
            }
        }
        out.outline_um = flip_poly_y(placement.outlines[best_idx]);
        out.outline_arcs_um = extract_outer_outline_arcs(pcb, out.outline_um, true);
    }

    // Interior cutouts.
    for (const Shape& cut : placement.cutouts) {
        if (cut.kind == Shape::Kind::Polygon && cut.pts.size() >= 3) {
            out.cutouts_um.push_back(flip_poly_y(cut.pts));
        } else {
            const Box bb = flip_box_y(cut.bbox());
            if (!bb.empty()) {
                out.cutouts_um.push_back({{bb.x0, bb.y0}, {bb.x1, bb.y0}, {bb.x1, bb.y1}, {bb.x0, bb.y1}});
            }
        }
    }

    // Footprint-forbid keepouts.
    for (const auto& ko : placement.keepouts) {
        if (!ko.forbid_footprints || ko.owner_index >= 0) continue;
        PlacerKeepout pk;
        pk.name = ko.name.empty() ? ko.uuid : ko.name;
        pk.kind = PlacerKeepoutKind::FootprintForbid;
        const bool front = ko.applies_to_side(PlacementSide::Front);
        const bool back = ko.applies_to_side(PlacementSide::Back);
        if (front && !back) pk.side = PlacerSidePreference::Front;
        else if (!front && back) pk.side = PlacerSidePreference::Back;
        else pk.side = PlacerSidePreference::Any;
        if (ko.outline_um.size() >= 3) {
            pk.polygon_um = flip_poly_y(ko.outline_um);
            for (const auto& ring : ko.cutouts_um) pk.cutouts_um.push_back(flip_poly_y(ring));
        }
        pk.box_um = flip_box_y(ko.bbox_um);
        out.keepouts.push_back(std::move(pk));
    }

    const auto layer_names = pcb.copper_layer_names();
    // Parts (sorted deterministically by reference, then UUID, preserving file order on ties).
    std::vector<std::size_t> part_order(placement.parts.size());
    for (std::size_t i = 0; i < part_order.size(); ++i) part_order[i] = i;
    std::stable_sort(part_order.begin(), part_order.end(), [&](std::size_t a, std::size_t b) {
        if (placement.parts[a].reference != placement.parts[b].reference) {
            return placement.parts[a].reference < placement.parts[b].reference;
        }
        return placement.parts[a].uuid < placement.parts[b].uuid;
    });

    if (rules != nullptr) out.rules = PlacementRuleTable::build(placement, *rules);
    std::set<std::string> net_names;
    const auto locked = placement.locked_group_members();
    out.parts.reserve(part_order.size());
    for (std::size_t idx : part_order) {
        const auto& src = placement.parts[idx];
        PlacerPart dst;
        dst.ref = src.reference;
        dst.uuid = src.uuid;
        dst.source_order = idx;
        dst.footprint = src.footprint;
        dst.value = src.value;
        const auto local_box = [&](const Box& b) {
            return src.side == PlacementSide::Back
                ? Box{-b.x1, -b.y1, -b.x0, -b.y0} : flip_box_y(b);
        };
        if (!src.local_body_um.empty()) dst.local_body_um = local_box(src.local_body_um);
        dst.sheet_name = src.sheetname;
        dst.group_names = src.group_names;
        dst.component_classes = src.component_classes;
        dst.local_courtyard_um = compute_local_courtyard_yup(src);
        dst.pos_um = {src.x_um, -src.y_um};
        dst.angle_deg = src.angle_deg;
        dst.side = (src.side == PlacementSide::Back) ? PlacerSide::Back : PlacerSide::Front;
        dst.locked = src.locked || (!src.uuid.empty() && locked.contains(src.uuid));
        dst.allow_side_flip = true;
        // A board obstacle would remain at the old position. Use a local
        // bound in the placer and check the exact rings after write-back.
        for (const auto& ko : placement.keepouts) {
            if (ko.owner_index != static_cast<int>(idx) || !ko.forbid_footprints ||
                !ko.applies_to_side(src.side) || ko.outline_um.empty()) continue;
            Box local;
            for (auto point : ko.outline_um) {
                auto v = kicad_unrotate_point(point - Vec2{src.x_um, src.y_um}, src.angle_deg);
                local.add(Vec2{src.side == PlacementSide::Back ? -v.x : v.x, -v.y});
            }
            dst.local_keepouts_um.push_back(local);
        }
        if (out.rules) dst.rule_class = out.rules->part_class(idx);

        // Undo the KiCad pose before taking bounds. This includes pad offsets
        // and custom primitives, even when the footprint is on the back.
        const Transform to_local{rotate({-src.x_um, -src.y_um}, src.angle_deg), src.angle_deg};
        dst.pins.reserve(src.pads.size());
        for (const auto& pad : src.pads) {
            if (!pad.has_copper()) continue;
            PlacerPin pin;
            pin.name = pad.pad_number;
            pin.net_name = pad.net_name;
            const double lx = (src.side == PlacementSide::Back) ? -pad.local_position_um.x
                                                                : pad.local_position_um.x;
            pin.local_pos_um = {lx, -pad.local_position_um.y};
            if (!pad.copper_bounds_complete) dst.copper_bounds_complete = false;
            for (const auto& shape : pad.copper_shapes_world) {
                dst.local_copper_um.add(local_box(to_local.apply(shape).bbox()));
            }
            if (pad.copper_shapes_world.empty()) {
                // Pad angles are absolute in the board file. Bound the pad in the local frame.
                const Vec2 axis = kicad_unrotate_point({1, 0}, pad.rotation_deg - src.angle_deg);
                const double hx = 0.5 * (std::abs(axis.x) * pad.size_um.x + std::abs(axis.y) * pad.size_um.y);
                const double hy = 0.5 * (std::abs(axis.y) * pad.size_um.x + std::abs(axis.x) * pad.size_um.y);
                dst.local_copper_um.add(pin.local_pos_um - Vec2{hx, hy});
                dst.local_copper_um.add(pin.local_pos_um + Vec2{hx, hy});
            }
            pin.pad_radius_um = std::max(50.0, 0.5 * std::max(pad.size_um.x, pad.size_um.y));
            pin.through_hole = (pad.pad_type == "thru_hole");
            pin.drill_um = pad.drill_um;
            pin.exposed = pad.exposed;
            pin.pad_side = dst.side;
            pin.pad_property = pad.pad_property;
            pin.clearance_um = pad.clearance_um;
            pin.solder_mask_margin_um = pad.solder_mask_margin_um;
            int last = -1;
            for (const auto& name : pad.copper_layers) {
                const auto it = std::find(layer_names.begin(), layer_names.end(), name);
                if (it == layer_names.end()) continue;
                const int layer = static_cast<int>(it - layer_names.begin());
                if (pin.layer < 0 || layer < pin.layer) pin.layer = layer;
                last = std::max(last, layer);
            }
            if (last > pin.layer) {
                pin.top_layer = pin.layer;
                pin.bot_layer = last;
            }
            if (!pad.copper_shapes_world.empty()) {
                const bool back = dst.side == PlacerSide::Back;
                Transform local{{}, back ? dst.angle_deg : -dst.angle_deg, back};
                local.offset = local.apply(dst.pos_um) * -1.0;
                pin.local_shape_um = local.apply(flip_shape_y(pad.copper_shapes_world.back()));
            }
            if (!pin.net_name.empty()) net_names.insert(pin.net_name);
            dst.pins.push_back(std::move(pin));
        }
        out.parts.push_back(std::move(dst));
    }

    // Nets with weights from Item 47 region inference and clearances from KiCadDesignRules.
    for (const std::string& net_name : net_names) {
        PlacerNet pn;
        pn.name = net_name;
        pn.weight = 1.0;
        if (regions != nullptr) {
            if (const auto* rw = regions->find_net_weight(net_name)) {
                if (rw->weight > 0.0 && std::isfinite(rw->weight)) {
                    pn.weight = rw->weight;
                }
            }
        }
        if (rules != nullptr) {
            for (const auto& cls_name : rules->net_classes_for_net(net_name)) {
                if (const auto* nc = rules->find_net_class(cls_name)) {
                    if (nc->clearance_um && *nc->clearance_um > pn.min_clearance_um) {
                        pn.min_clearance_um = *nc->clearance_um;
                    }
                }
            }
        }
        out.nets.push_back(std::move(pn));
    }

    return out;
}

std::vector<PlacementMove> extract_placement_moves(
    const PlacementBoard& initial_placement,
    const PlacerBoard& placed_board) {
    const PlacementIdentityTable init_ids = build_placement_identities(initial_placement);
    const PlacerIdentityTable placed_ids = resolve_placer_identities(placed_board);

    std::map<std::string, std::size_t> uuid_counts;
    for (const auto& p : initial_placement.parts) {
        if (!p.uuid.empty()) ++uuid_counts[p.uuid];
    }

    std::vector<PlacementMove> moves;
    moves.reserve(placed_board.parts.size());
    for (std::size_t pi = 0; pi < placed_board.parts.size(); ++pi) {
        const auto& pp = placed_board.parts[pi];
        std::optional<std::size_t> orig_idx;
        if (pp.source_order.has_value() && *pp.source_order < initial_placement.parts.size()) {
            const auto& cand = initial_placement.parts[*pp.source_order];
            if (cand.reference == pp.ref && cand.uuid == pp.uuid) {
                orig_idx = *pp.source_order;
            }
        }
        if (!orig_idx) {
            const PartMatch m = init_ids.resolve(placed_ids.parts[pi].key);
            if (m.kind == PartMatchKind::Unique) orig_idx = m.index;
        }
        if (!orig_idx && !pp.uuid.empty()) {
            const PartMatch m = init_ids.resolve(pp.uuid);
            if (m.kind == PartMatchKind::Unique) orig_idx = m.index;
        }
        if (!orig_idx && !pp.ref.empty()) {
            const PartMatch m = init_ids.resolve(pp.ref);
            if (m.kind == PartMatchKind::Unique) orig_idx = m.index;
        }
        if (!orig_idx) continue;

        const PlacementPart& orig = initial_placement.parts[*orig_idx];
        if (orig.locked) continue;
        const double new_x = pp.pos_um.x;
        const double new_y = -pp.pos_um.y;
        const PlacementSide new_side =
            (pp.side == PlacerSide::Back) ? PlacementSide::Back : PlacementSide::Front;
        double ang_diff = std::fmod(std::abs(pp.angle_deg - orig.angle_deg), 360.0);
        if (ang_diff > 180.0) ang_diff = 360.0 - ang_diff;
        const bool moved = std::abs(new_x - orig.x_um) > 1e-6 ||
                           std::abs(new_y - orig.y_um) > 1e-6 ||
                           ang_diff > 1e-6 ||
                           new_side != orig.side;
        if (!moved) continue;
        PlacementMove m;
        m.ref = orig.reference;
        m.uuid = orig.uuid;
        if (orig.uuid.empty() || uuid_counts[orig.uuid] > 1) {
            m.footprint_index = *orig_idx;
        }
        m.new_x_um = new_x;
        m.new_y_um = new_y;
        // The placer mirrors local X. The KiCad writer mirrors local Y.
        // A half turn makes both transforms put the same pads on the board.
        m.new_angle_deg = new_side == orig.side ? pp.angle_deg : std::fmod(pp.angle_deg + 180.0, 360.0);
        m.new_side = new_side;
        moves.push_back(std::move(m));
    }
    std::sort(moves.begin(), moves.end(), [](const PlacementMove& a, const PlacementMove& b) {
        if (a.ref != b.ref) return a.ref < b.ref;
        if (a.uuid != b.uuid) return a.uuid < b.uuid;
        return a.footprint_index.value_or(0) < b.footprint_index.value_or(0);
    });
    return moves;
}

enum class PadGeometry { Envelope, PlacementLoop, VerifyImport };

static Board build_native_board(
    const KiCadPcb& pcb,
    const PlacementBoard& placement,
    const KiCadDesignRules* rules,
    double default_width_um,
    double default_clearance_um,
    double default_via_diameter_um,
    double default_via_drill_um,
    PadGeometry geometry, bool layout_clearances = false) {
    const ResolvedBoardDesignRules br = resolve_board_design_rules(
        rules, default_width_um, default_clearance_um, default_via_diameter_um, default_via_drill_um);

    Board board;
    board.name = pcb.generator.empty() ? "board" : pcb.generator;
    board.resolution_unit = "um";
    board.resolution_value = 10.0;
    board.default_width = br.default_width_um;
    board.default_clearance = br.default_clearance_um;

    // 1. Copper layers sorted by copper_order (0 = F.Cu, ..., N-1 = B.Cu).
    std::vector<const KiCadLayer*> copper_layers;
    for (const auto& lay : pcb.layers) {
        if (lay.is_copper) copper_layers.push_back(&lay);
    }
    std::sort(copper_layers.begin(), copper_layers.end(),
              [](const KiCadLayer* a, const KiCadLayer* b) {
                  return a->copper_order < b->copper_order;
              });
    std::map<std::string, int> layer_idx_map;
    for (const auto* lay : copper_layers) {
        const int idx = static_cast<int>(board.layers.size());
        board.layers.push_back({lay->canonical_name, lay->kind == KiCadLayerKind::Power});
        layer_idx_map[lay->canonical_name] = idx;
    }
    if (board.layers.empty()) {
        board.layers.push_back({"F.Cu", false});
        board.layers.push_back({"B.Cu", false});
        layer_idx_map["F.Cu"] = 0;
        layer_idx_map["B.Cu"] = 1;
    }

    // 2. Default through-via padstack.
    {
        ViaPadstack vp;
        const int bot = static_cast<int>(board.layers.size()) - 1;
        vp.diameter = br.default_via_dia_um;
        vp.drill = br.default_via_drill_um;
        vp.top = 0;
        vp.bot = bot;
        vp.kind = ViaKind::Through;
        vp.name = "Via[0-" + std::to_string(bot) + "]_" +
                  std::to_string(static_cast<int>(std::llround(vp.diameter))) + ":" +
                  std::to_string(static_cast<int>(std::llround(vp.drill))) + "_um";
        board.vias.push_back(std::move(vp));
    }

    // 3. Outlines, cutouts, and routing keepouts (KiCad Y-down -> Board Y-up).
    for (const auto& outline : placement.outlines) {
        if (outline.size() >= 3) {
            board.boundaries.push_back(flip_poly_y(outline));
        }
    }
    auto poly_key = [](const std::vector<Vec2>& pts) {
        Box bb;
        for (const Vec2& p : pts) bb.add(p);
        return std::tuple<double, double, double, double, std::size_t>{bb.x0, bb.y0, bb.x1, bb.y1, pts.size()};
    };
    std::sort(board.boundaries.begin(), board.boundaries.end(),
              [&](const auto& a, const auto& b) { return poly_key(a) < poly_key(b); });
    for (const Shape& cut : placement.cutouts) {
        Shape flipped = flip_shape_y(cut);
        board.cutouts.push_back(flipped);
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = -1;
        ko.shape = std::move(flipped);
        ko.name = "board_cutout";
        board.keepouts.push_back(std::move(ko));
    }
    std::sort(board.cutouts.begin(), board.cutouts.end(), [](const Shape& a, const Shape& b) {
        const Box ba = a.bbox(), bb = b.bbox();
        return std::tie(ba.x0, ba.y0, ba.x1, ba.y1) < std::tie(bb.x0, bb.y0, bb.x1, bb.y1);
    });
    for (const auto& ko : placement.keepouts) {
        if (!ko.forbid_tracks && !ko.forbid_vias) continue;
        if (ko.outline_um.size() < 3) continue;
        Shape poly = Shape::polygon(flip_poly_y(ko.outline_um));
        for (const auto& ring : ko.cutouts_um) poly.holes.push_back(Shape::polygon(flip_poly_y(ring)));
        Keepout::Kind kind = Keepout::Kind::All;
        if (ko.forbid_tracks && !ko.forbid_vias) kind = Keepout::Kind::Wire;
        else if (!ko.forbid_tracks && ko.forbid_vias) kind = Keepout::Kind::Via;

        bool all_layers = ko.layers.empty();
        std::vector<int> layer_ids;
        for (const auto& ln : ko.layers) {
            if (ln == "*.Cu") {
                all_layers = true;
                break;
            }
            const auto it = layer_idx_map.find(ln);
            if (it != layer_idx_map.end()) layer_ids.push_back(it->second);
        }
        std::sort(layer_ids.begin(), layer_ids.end());
        layer_ids.erase(std::unique(layer_ids.begin(), layer_ids.end()), layer_ids.end());
        if (all_layers) {
            Keepout out_ko;
            out_ko.kind = kind;
            out_ko.source = Keepout::Source::RuleArea;
            out_ko.layer = -1;
            out_ko.shape = poly;
            out_ko.name = ko.name;
            board.keepouts.push_back(std::move(out_ko));
        } else {
            for (int li : layer_ids) {
                Keepout out_ko;
                out_ko.kind = kind;
                out_ko.source = Keepout::Source::RuleArea;
                out_ko.layer = li;
                out_ko.shape = poly;
                out_ko.name = ko.name;
                board.keepouts.push_back(std::move(out_ko));
            }
        }
    }
    std::sort(board.keepouts.begin(), board.keepouts.end(), [](const Keepout& a, const Keepout& b) {
        const Box ba = a.shape.bbox(), bb = b.shape.bbox();
        return std::tuple<int, int, int, const std::string&, double, double, double, double>{
                   a.layer, static_cast<int>(a.kind), a.allowed_net, a.name, ba.x0, ba.y0, ba.x1, ba.y1} <
               std::tuple<int, int, int, const std::string&, double, double, double, double>{
                   b.layer, static_cast<int>(b.kind), b.allowed_net, b.name, bb.x0, bb.y0, bb.x1, bb.y1};
    });

    // 4. Nets (canonical sorted by name, skipping unnamed net 0).
    std::vector<std::string> sorted_nets;
    {
        std::set<std::string> seen;
        for (const auto& kn : pcb.nets) {
            if (!kn.name.empty() && seen.insert(kn.name).second) {
                sorted_nets.push_back(kn.name);
            }
        }
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (!pad.net_name.empty() && seen.insert(pad.net_name).second) {
                    sorted_nets.push_back(pad.net_name);
                }
            }
        }
        std::sort(sorted_nets.begin(), sorted_nets.end());
    }

    std::map<std::string, int> net_idx_map;
    board.nets.reserve(sorted_nets.size());
    for (const std::string& net_name : sorted_nets) {
        Net n;
        n.name = net_name;
        n.width = br.default_width_um;
        n.clearance = br.default_clearance_um;
        n.via = 0;
        n.class_name = "Default";
        if (rules != nullptr) {
            const auto classes = rules->net_classes_for_net(net_name);
            if (!classes.empty()) {
                std::string joined;
                for (std::size_t ci = 0; ci < classes.size(); ++ci) {
                    if (ci > 0) joined += ",";
                    joined += classes[ci];
                    if (const auto* nc = rules->find_net_class(classes[ci])) {
                        if (nc->track_width_um && *nc->track_width_um > n.width) {
                            n.width = *nc->track_width_um;
                        }
                        if (nc->clearance_um && *nc->clearance_um > n.clearance) {
                            n.clearance = *nc->clearance_um;
                        }
                    }
                }
                n.class_name = std::move(joined);
            }
        }
        const int ni = static_cast<int>(board.nets.size());
        net_idx_map[net_name] = ni;
        board.nets.push_back(std::move(n));
    }

    // 5. Pads (canonical footprint order by reference, then canonical pad order within footprint).
    std::vector<std::size_t> fp_order(pcb.footprints.size());
    for (std::size_t i = 0; i < fp_order.size(); ++i) fp_order[i] = i;
    std::stable_sort(fp_order.begin(), fp_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& fa = pcb.footprints[a];
        const auto& fb = pcb.footprints[b];
        return std::tie(fa.reference, fa.uuid, fa.position_um.x, fa.position_um.y) <
               std::tie(fb.reference, fb.uuid, fb.position_um.x, fb.position_um.y);
    });

    for (std::size_t fi : fp_order) {
        const auto& fp = pcb.footprints[fi];
        const auto nodes = fp.top_level_index < pcb.root.items.size()
                               ? pcb.root.items[fp.top_level_index].find_all("pad") : std::vector<const KiCadSExpr*>{};
        std::vector<std::size_t> pad_order(fp.pads.size());
        for (std::size_t i = 0; i < pad_order.size(); ++i) pad_order[i] = i;
        std::sort(pad_order.begin(), pad_order.end(), [&](std::size_t a, std::size_t b) {
            const auto& pa = fp.pads[a];
            const auto& pb = fp.pads[b];
            return std::tie(pa.pad_number, pa.position_um.x, pa.position_um.y, pa.pad_type, pa.uuid) <
                   std::tie(pb.pad_number, pb.position_um.x, pb.position_um.y, pb.pad_type, pb.uuid);
        });
        for (std::size_t i : pad_order) {
            const auto& kpad = fp.pads[i];
            if (kpad.pad_type == "np_thru_hole") {
                if (kpad.drill_um > 0.0) {
                    PadClearance pc;
                    pc.uuid = kpad.uuid;
                    pc.net = -1;
                    pc.floor = br.hole_clearance_um;
                    pc.holes.push_back(Shape::circle(flip_y(kpad.position_um), kpad.drill_um * 0.5));
                    board.pad_clearances.push_back(std::move(pc));
                }
                double drill_y = kpad.drill_um;
                if (i < nodes.size()) {
                    const auto* drill = nodes[i]->find("drill");
                    if (drill && drill->size() >= 4 && drill->atom_at(1) == "oval")
                        drill_y = drill->number_at(3) * 1000.0;
                }
                if (kpad.size_um.x <= kpad.drill_um && kpad.size_um.y <= drill_y) continue;
            }
            const bool ring_all = kpad.pad_type == "np_thru_hole" && !kpad.has_layer_list;
            if (!ring_all && kpad.copper_layers.empty()) continue;

            Pad pad;
            pad.ref = kpad.footprint_ref.empty() ? fp.reference : kpad.footprint_ref;
            pad.pin = kpad.pad_number;
            pad.pos = flip_y(kpad.position_um);
            const auto nit = net_idx_map.find(kpad.net_name);
            pad.net = (nit != net_idx_map.end() && kpad.pad_type != "np_thru_hole") ? nit->second : -1;

            // Pad numbers can repeat; sort by number, position, type and UUID so reader
            // declaration order cannot reach routing decisions.
            // At radius ratio 1/2 the pad is an oval. Landing in a corner of its
            // bounding box leaves an open after write-back (mixer J5).
            const auto* node = i < nodes.size() ? nodes[i] : nullptr;
            const auto* ratio = node && geometry == PadGeometry::PlacementLoop
                                    ? node->find("roundrect_rratio") : nullptr;
            const bool oval = ratio && ratio->size() == 2 && ratio->number_at(1) == 0.5 &&
                              !node->find("chamfer") && !node->find("padstack");
            const bool rounded = kpad.pad_shape == "roundrect" && (geometry == PadGeometry::VerifyImport || oval);
            const Shape world_yup = flip_shape_y(rounded ? verifier_pad_shape(kpad, *nodes.at(i))
                                                        : kpad.copper_shape_world());
            if (ring_all) {
                for (std::size_t layer = 0; layer < board.layers.size(); ++layer)
                    pad.copper.push_back({static_cast<int>(layer), world_yup});
            }
            std::vector<Shape> primitives;
            if (pad.net < 0 && kpad.pad_shape == "custom" && i < nodes.size() && nodes[i]->find("primitives")) {
                bool complete = false;
                primitives = extract_pad_copper_shapes(kpad, nodes[i], complete);
                if (!complete) throw std::runtime_error("cannot check all copper of custom pad " + pad.ref + "." +
                                                         pad.pin + " without a net");
                if (!primitives.empty()) primitives.pop_back();
            }
            for (const auto& ln : kpad.copper_layers) {
                const auto lit = layer_idx_map.find(ln);
                if (lit != layer_idx_map.end()) {
                    pad.copper.push_back({lit->second, world_yup});
                    for (const auto& shape : primitives) pad.copper.push_back({lit->second, flip_shape_y(shape)});
                }
            }
            std::sort(pad.copper.begin(), pad.copper.end(),
                      [](const LayerShape& a, const LayerShape& b) { return a.layer < b.layer; });
            if (pad.copper.empty()) continue;

            const int pad_idx = static_cast<int>(board.pads.size());
            board.pads.push_back(std::move(pad));
            if (pad.net >= 0) {
                board.nets[static_cast<std::size_t>(pad.net)].pads.push_back(pad_idx);
            }
        }
    }

    // Plan item 1107: always preserve pad/footprint local copper clearances and custom
    // fiducial solder-mask clearances in native routing boards (including unnetted fiducials).
    (void)layout_clearances;
    detail::apply_native_pad_clearances(board, pcb, br.hole_clearance_um, br.default_clearance_um);

    return board;
}

Board build_router_board_from_kicad_pcb(
    const KiCadPcb& pcb, const PlacementBoard& placement, const KiCadDesignRules* rules,
    double width, double clearance, double diameter, double drill) {
    return build_native_board(pcb, placement, rules, width, clearance, diameter, drill, PadGeometry::Envelope);
}

Board build_verifier_board_from_kicad_pcb(
    const KiCadPcb& pcb, const PlacementBoard& placement, const KiCadDesignRules* rules) {
    const ResolvedBoardDesignRules defaults;
    return build_native_board(pcb, placement, rules, defaults.default_width_um, defaults.default_clearance_um,
                              defaults.default_via_dia_um, defaults.default_via_drill_um, PadGeometry::VerifyImport);
}

ThermalDcBoard build_thermal_dc_board_from_routed(
    const Board& board,
    const RouteResult& route_result,
    const KiCadStackup& stackup,
    const PlacementBoard& placement,
    const std::vector<ThermalPartSpec>& part_specs,
    const std::vector<NetCurrentSpec>& net_currents,
    const ThermalDcMaterials& materials,
    const CurrentInferReport* infer_report) {
    ThermalDcBoard tdc;
    tdc.materials = materials;
    tdc.domain_um = board.outline_bbox();

    std::vector<std::string> layer_names;
    layer_names.reserve(board.layers.size());
    for (const auto& l : board.layers) layer_names.push_back(l.name);
    tdc.stackup = ThermalDcStackup::from_kicad_stackup(stackup, layer_names);

    // 1. Pads from Board (in consistent Board Y-up coordinates), preserving drill diameters
    // from PlacementBoard so plated through-hole pads conduct between copper layers.
    // Match build_native_board's exact canonical (reference, uuid, file_order) sequence.
    std::vector<std::size_t> part_order(placement.parts.size());
    for (std::size_t i = 0; i < part_order.size(); ++i) part_order[i] = i;
    std::stable_sort(part_order.begin(), part_order.end(), [&](std::size_t a, std::size_t b) {
        if (placement.parts[a].reference != placement.parts[b].reference) {
            return placement.parts[a].reference < placement.parts[b].reference;
        }
        return placement.parts[a].uuid < placement.parts[b].uuid;
    });
    std::map<std::pair<std::string, std::string>, std::vector<const PlacementPad*>> physical;
    for (auto rit = part_order.rbegin(); rit != part_order.rend(); ++rit) {
        const auto& pp = placement.parts[*rit];
        for (auto it = pp.pads.rbegin(); it != pp.pads.rend(); ++it) {
            if (it->has_copper()) physical[{pp.reference, it->pad_number}].push_back(&*it);
        }
    }

    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        const Pad& p = board.pads[pi];
        if (p.copper.empty()) continue;
        int min_l = static_cast<int>(board.layers.size());
        int max_l = -1;
        for (const auto& cs : p.copper) {
            if (cs.layer < 0) {
                min_l = 0;
                max_l = static_cast<int>(board.layers.size()) - 1;
            } else {
                min_l = std::min(min_l, cs.layer);
                max_l = std::max(max_l, cs.layer);
            }
        }
        if (max_l < 0) continue;
        CopperPad cp;
        cp.net = (p.net >= 0 && static_cast<std::size_t>(p.net) < board.nets.size())
                     ? board.nets[static_cast<std::size_t>(p.net)].name
                     : std::string{};
        cp.ref = p.ref;
        cp.pin = p.pin;
        cp.layer = min_l;
        if (max_l > min_l) {
            cp.top_layer = min_l;
            cp.bot_layer = max_l;
        }
        cp.shape_um = p.copper.front().shape;
        cp.center_um = p.pos;
        auto& matches = physical[{p.ref, p.pin}];
        if (!matches.empty()) {
            std::size_t best_idx = matches.size() - 1;
            double best_d2 = std::numeric_limits<double>::infinity();
            for (std::size_t mi = 0; mi < matches.size(); ++mi) {
                const Vec2 mpos = flip_y(matches[mi]->position_um);
                const double dx = mpos.x - p.pos.x;
                const double dy = mpos.y - p.pos.y;
                const double d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_idx = mi;
                }
            }
            cp.exposed = matches[best_idx]->exposed;
            cp.drill_um = matches[best_idx]->drill_um;
            matches.erase(matches.begin() + static_cast<std::ptrdiff_t>(best_idx));
        }
        if (cp.drill_um <= 0.0 && max_l > min_l) {
            const Box bb = cp.shape_um.bbox();
            const double span = bb.empty() ? 600.0 : std::min(bb.x1 - bb.x0, bb.y1 - bb.y0);
            cp.drill_um = std::max(150.0, std::min(600.0, span * 0.5));
        }
        cp.id = p.ref + "-" + p.pin;
        tdc.pads.push_back(std::move(cp));
    }

    // 2. Routed tracks and vias from RouteResult.
    const std::size_t n_nets = std::min(board.nets.size(), route_result.nets.size());
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        const std::string& net_name = board.nets[ni].name;
        const NetRoute& nr = route_result.nets[ni];
        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            const RoutedWire& w = nr.wires[wi];
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                if (norm(w.pts[k + 1] - w.pts[k]) <= 1e-6) continue;
                CopperTrack tr;
                tr.net = net_name;
                tr.layer = w.layer;
                tr.start_um = w.pts[k];
                tr.end_um = w.pts[k + 1];
                tr.width_um = w.width;
                tr.id = net_name + "_w" + std::to_string(wi) + "_" + std::to_string(k);
                tdc.tracks.push_back(std::move(tr));
            }
        }
        for (std::size_t vi = 0; vi < nr.vias.size(); ++vi) {
            const RoutedVia& rv = nr.vias[vi];
            if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= board.vias.size()) continue;
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(rv.padstack)];
            const LayerSpan span = effective_via_span(board, vp);
            CopperVia cv;
            cv.net = net_name;
            cv.pos_um = rv.pos;
            cv.diameter_um = vp.diameter;
            cv.drill_um = resolve_via_drill_um(vp);
            cv.top_layer = std::max(0, span.from);
            cv.bot_layer = std::min(static_cast<int>(board.layers.size()) - 1, span.to);
            if (cv.bot_layer < cv.top_layer) std::swap(cv.top_layer, cv.bot_layer);
            cv.plating_um = materials.via_plating_um;
            cv.id = net_name + "_v" + std::to_string(vi);
            tdc.vias.push_back(std::move(cv));
        }
    }

    // 3. Planned power-plane zones & pre-existing board planes.
    for (std::size_t zi = 0; zi < route_result.power_planes.zones.size(); ++zi) {
        const auto& pz = route_result.power_planes.zones[zi];
        if (pz.outline_dsn.size() < 3) continue;
        CopperPour pour;
        pour.net = pz.net_name;
        pour.layer = pz.layer;
        pour.outline_um = pz.outline_dsn;
        pour.id = "plane_" + std::to_string(zi);
        tdc.pours.push_back(std::move(pour));
    }
    for (std::size_t pi = 0; pi < board.planes.size(); ++pi) {
        const auto& bp = board.planes[pi];
        if (bp.outline.size() < 3 || bp.net < 0 ||
            static_cast<std::size_t>(bp.net) >= board.nets.size()) {
            continue;
        }
        CopperPour pour;
        pour.net = board.nets[static_cast<std::size_t>(bp.net)].name;
        pour.layer = bp.layer;
        pour.outline_um = bp.outline;
        pour.holes_um = bp.windows;
        pour.id = "board_plane_" + std::to_string(pi);
        tdc.pours.push_back(std::move(pour));
    }

    // 4. Include specified loads (also zero) and parts with an explicit temp_limit_c
    // so solve_coupled_thermal_dc evaluates exact real-copper temperatures for both heaters
    // and temperature-sensitive neighbors like capacitors).
    const PlacementIdentityTable ids = build_placement_identities(placement);

    std::vector<const ThermalPartSpec*> sorted_specs;
    for (const auto& sp : part_specs) {
        if (sp.power_specified || sp.power_w > 0.0 || sp.temp_limit_c || sp.package.theta_jb_c_per_w) {
            sorted_specs.push_back(&sp);
        }
    }
    std::sort(sorted_specs.begin(), sorted_specs.end(),
              [](const ThermalPartSpec* a, const ThermalPartSpec* b) {
                  if (a->ref != b->ref) return a->ref < b->ref;
                  return a->uuid < b->uuid;
              });

    const int bottom_layer = std::max(0, static_cast<int>(board.layers.size()) - 1);
    for (const ThermalPartSpec* sp : sorted_specs) {
        PartMatch m;
        if (!sp->uuid.empty()) m = ids.resolve(sp->uuid);
        else m = ids.resolve(sp->ref);
        if (m.kind != PartMatchKind::Unique) continue;
        const PlacementPart& pp = placement.parts[m.index];
        PartHeatSource hs;
        hs.ref = pp.reference;
        hs.uuid = ids.keys[m.index];
        hs.layer = (pp.side == PlacementSide::Back) ? bottom_layer : 0;
        hs.power_w = std::max(0.0, sp->power_w);
        hs.package = sp->package;

        Box fp_k = pp.active_courtyard().bbox_um;
        if (fp_k.empty()) {
            for (const auto& pad : pp.pads) {
                const double hx = std::max(250.0, pad.size_um.x * 0.5);
                const double hy = std::max(250.0, pad.size_um.y * 0.5);
                fp_k.add(Vec2{pad.position_um.x - hx, pad.position_um.y - hy});
                fp_k.add(Vec2{pad.position_um.x + hx, pad.position_um.y + hy});
            }
        }
        if (fp_k.empty()) {
            fp_k = {pp.x_um - 500.0, pp.y_um - 500.0, pp.x_um + 500.0, pp.y_um + 500.0};
        }
        hs.footprint_um = flip_box_y(fp_k);
        if (sp->package_area_mm2 && *sp->package_area_mm2 > 0.0) {
            const double side = std::sqrt(*sp->package_area_mm2) * 1000.0;
            const Vec2 c{0.5 * (hs.footprint_um.x0 + hs.footprint_um.x1),
                         0.5 * (hs.footprint_um.y0 + hs.footprint_um.y1)};
            hs.footprint_um = {c.x - 0.5 * side, c.y - 0.5 * side,
                               c.x + 0.5 * side, c.y + 0.5 * side};
        }
        tdc.heat_sources.push_back(std::move(hs));
    }

    // 5. Balanced DC pad currents per net for real-copper IR-drop & Joule-heating solve.
    // Accumulate net-by-net in canonical order so Kirchhoff balance holds strictly.
    std::map<std::string, std::map<std::pair<std::string, std::string>, double>> net_pad_curr;
    std::map<std::string, std::pair<std::string, std::string>> net_ref_pad;

    for (const auto& nc : net_currents) {
        if (!(nc.current_a > 0.0) || !std::isfinite(nc.current_a)) continue;
        const int ni = board.net_index(nc.net);
        if (ni < 0 || static_cast<std::size_t>(ni) >= n_nets) continue;
        // Skip nets that have no routed copper (unrouted nets are caught separately).
        if (!route_result.nets[static_cast<std::size_t>(ni)].complete()) continue;

        std::vector<PadRef> src_pads;
        std::vector<PadRef> dst_pads;
        resolve_net_source_sink_pads(board, ni, nc, infer_report, src_pads, dst_pads);
        if (src_pads.empty() || dst_pads.empty()) continue;

        // Avoid adding overlapping currents twice if a net has both net-level and branch specs:
        // distribute +I equally across src_pads and -I equally across dst_pads.
        const double src_each = nc.current_a / static_cast<double>(src_pads.size());
        const double dst_each = nc.current_a / static_cast<double>(dst_pads.size());
        auto& pm = net_pad_curr[nc.net];
        for (const auto& sp : src_pads) pm[{sp.ref, sp.pin}] += src_each;
        for (const auto& dp : dst_pads) pm[{dp.ref, dp.pin}] -= dst_each;
        if (net_ref_pad.find(nc.net) == net_ref_pad.end()) {
            net_ref_pad[nc.net] = {dst_pads.front().ref, dst_pads.front().pin};
        }
    }

    for (const auto& [net_name, pm] : net_pad_curr) {
        const auto ref_it = net_ref_pad.find(net_name);
        for (const auto& [rp, cur] : pm) {
            if (std::abs(cur) <= 1e-12 &&
                (ref_it == net_ref_pad.end() || ref_it->second != rp)) {
                continue;
            }
            NetPadCurrent npc;
            npc.net = net_name;
            npc.ref = rp.first;
            npc.pin = rp.second;
            npc.current_a = cur;
            if (ref_it != net_ref_pad.end() && ref_it->second == rp) {
                npc.fixed_voltage_v = 0.0;
            }
            tdc.pad_currents.push_back(std::move(npc));
        }
    }

    return tdc;
}

std::string write_placed_routed_kicad_pcb(
    const KiCadPcb& initial_pcb,
    const std::vector<PlacementMove>& moves,
    const Board& routed_board,
    const RouteResult& route_result,
    bool replace_existing_copper,
    std::vector<std::string>* errors,
    const std::vector<PlannedPlaneZone>& extra_zones) {
    std::string placed_text = initial_pcb.raw_text;
    if (!moves.empty()) {
        const PlacementWriteResult pwr = apply_placement_moves_to_pcb_text(initial_pcb.raw_text, moves);
        if (!pwr.ok) {
            if (errors) {
                errors->insert(errors->end(), pwr.errors.begin(), pwr.errors.end());
            }
            return {};
        }
        placed_text = pwr.pcb_text;
    }

    KiCadPcb placed_pcb;
    try {
        placed_pcb = read_kicad_pcb(placed_text);
    } catch (const std::exception& ex) {
        if (errors) errors->push_back(std::string("failed to re-parse placed .kicad_pcb: ") + ex.what());
        return {};
    }

    KiCadEditSet edits;
    if (replace_existing_copper) {
        for (const auto& seg : placed_pcb.segments) {
            if (seg.top_level_index > 0) edits.remove_top_level_indices.push_back(seg.top_level_index);
        }
        for (const auto& via : placed_pcb.vias) {
            if (via.top_level_index > 0) edits.remove_top_level_indices.push_back(via.top_level_index);
        }
        if (!route_result.power_planes.zones.empty()) {
            for (const auto& z : placed_pcb.zones) {
                if (!z.is_keepout && z.top_level_index > 0) {
                    edits.remove_top_level_indices.push_back(z.top_level_index);
                }
            }
        }
    }

    const std::size_t n_nets = std::min(routed_board.nets.size(), route_result.nets.size());
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        const std::string& net_name = routed_board.nets[ni].name;
        const KiCadNet* knet = placed_pcb.find_net(net_name);
        const int net_id = knet ? knet->id : -1;
        const NetRoute& nr = route_result.nets[ni];

        for (const auto& w : nr.wires) {
            if (w.layer < 0 || static_cast<std::size_t>(w.layer) >= routed_board.layers.size()) continue;
            const std::string& layer_name = routed_board.layers[static_cast<std::size_t>(w.layer)].name;
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                if (norm(w.pts[k + 1] - w.pts[k]) <= 1e-6) continue;
                KiCadSegment seg;
                seg.start_um = flip_y(w.pts[k]);
                seg.end_um = flip_y(w.pts[k + 1]);
                seg.width_um = w.width;
                seg.layer = layer_name;
                seg.net_name = net_name;
                seg.net_id = net_id;
                edits.add_segments.push_back(std::move(seg));
            }
        }

        for (const auto& rv : nr.vias) {
            if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= routed_board.vias.size()) continue;
            KiCadVia kv = make_kicad_via(routed_board, static_cast<int>(ni), rv.padstack, rv.pos,
                                         /*flip_y=*/true, &placed_pcb);
            kv.net_id = net_id;
            edits.add_vias.push_back(std::move(kv));
        }
    }

    for (std::size_t zi = 0; zi < route_result.power_planes.zones.size(); ++zi) {
        KiCadZone kz = planned_zone_to_kicad(route_result.power_planes.zones[zi], zi);
        if (const KiCadNet* knet = placed_pcb.find_net(kz.net_name)) kz.net_id = knet->id;
        edits.add_zones.push_back(std::move(kz));
    }

    for (std::size_t zi = 0; zi < extra_zones.size(); ++zi) {
        KiCadZone kz = planned_zone_to_kicad(extra_zones[zi], route_result.power_planes.zones.size() + zi);
        if (const KiCadNet* knet = placed_pcb.find_net(kz.net_name)) kz.net_id = knet->id;
        edits.add_zones.push_back(std::move(kz));
    }

    for (const auto& ov : route_result.power_planes.solid_pad_overrides) {
        KiCadPadZoneConnectEdit pe;
        pe.footprint_ref = ov.ref;
        pe.pad_number = ov.pin;
        pe.zone_connect = 2;
        pe.position_um = flip_y(ov.pos_dsn);
        edits.set_pad_zone_connect.push_back(std::move(pe));
    }
    for (const auto& tp : route_result.power_planes.thermal_pad_overrides) {
        KiCadPadThermalEdit te;
        te.footprint_ref = tp.ref;
        te.pad_number = tp.pin;
        te.thermal_gap_um = tp.thermal_gap_um;
        te.thermal_bridge_width_um = tp.thermal_bridge_width_um;
        te.position_um = flip_y(tp.pos_dsn);
        edits.set_pad_thermal_relief.push_back(std::move(te));
    }

    return placed_pcb.write_with_edits(edits);
}

// ---------------------------------------------------------------------------
// Copper weight resolution & real-copper current verification
// ---------------------------------------------------------------------------

std::vector<PlaceRouteLoopLayerCopper> resolve_loop_copper_weights(
    const KiCadStackup& stackup,
    const std::vector<std::string>& layer_names) {
    std::vector<PlaceRouteLoopLayerCopper> out;
    out.reserve(layer_names.size());
    const std::size_t n = layer_names.size();
    for (std::size_t i = 0; i < n; ++i) {
        const bool is_outer = (i == 0 || i + 1 == n);
        const LayerCopperThickness lct =
            resolve_layer_copper_thickness_um(stackup, layer_names[i], is_outer);
        PlaceRouteLoopLayerCopper entry;
        entry.layer_name = layer_names[i];
        entry.copper_order = static_cast<int>(i);
        entry.is_outer = is_outer;
        entry.thickness_um = lct.valid ? lct.finished_thickness_um
                                       : (is_outer ? kDefaultOuterThicknessUm : kDefaultInnerThicknessUm);
        entry.thickness_oz = entry.thickness_um / kCopperOzToUm;
        entry.source = lct.source;
        out.push_back(std::move(entry));
    }
    return out;
}

ParallelViaEscalationResult escalate_parallel_transition_vias(
    const Board& board,
    const RouterOptions& route_opt,
    const std::map<std::string, int>& net_required_vias,
    RouteResult& route_result,
    int max_vias_per_transition) {
    ParallelViaEscalationResult out;
    if (net_required_vias.empty() || max_vias_per_transition <= 1) return out;

    const int nl = static_cast<int>(board.layers.size());
    if (nl < 2) return out;
    const std::size_t baseline_viols = verify_routes(board, route_result, route_opt).size();
    const double edge_clr = std::max(route_opt.edge_clearance_um, 150.0);

    for (const auto& [net_name, req_raw] : net_required_vias) {
        const int target_vias = std::min(req_raw, max_vias_per_transition);
        if (target_vias <= 1) continue;
        const int ni = board.net_index(net_name);
        if (ni < 0 || static_cast<std::size_t>(ni) >= route_result.nets.size()) continue;

        const Net& bn = board.nets[static_cast<std::size_t>(ni)];
        NetRoute& nr = route_result.nets[static_cast<std::size_t>(ni)];
        if (nr.vias.empty()) continue;

        const std::vector<RoutedVia> base_vias = nr.vias;
        const std::size_t nv = base_vias.size();

        // Compute per-layer copper components touching each base via so already-parallel vias
        // share one transition group while separate transitions escalate independently.
        std::vector<std::vector<int>> via_comp(nv, std::vector<int>(static_cast<std::size_t>(nl), -1));
        std::vector<std::vector<int>> via_layers(nv);
        std::vector<std::map<int, double>> via_layer_wire_w(nv);

        for (int l = 0; l < nl; ++l) {
            struct Obj {
                Shape sh;
                Box bb;
                int via_idx = -1;
            };
            std::vector<Obj> objs;
            for (int pi : bn.pads) {
                if (pi < 0 || static_cast<std::size_t>(pi) >= board.pads.size()) continue;
                for (const auto& cs : board.pads[static_cast<std::size_t>(pi)].copper) {
                    if (cs.layer == -1 || cs.layer == l) {
                        objs.push_back({cs.shape, cs.shape.bbox(), -1});
                    }
                }
            }
            for (const RoutedWire& w : nr.wires) {
                if (w.layer != l) continue;
                const double hw = 0.5 * std::max(w.width, 1.0);
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    Shape s = Shape::capsule(w.pts[k], w.pts[k + 1], hw);
                    objs.push_back({s, s.bbox(), -1});
                }
            }
            const std::size_t non_via_cnt = objs.size();
            for (std::size_t vi = 0; vi < nv; ++vi) {
                const RoutedVia& rv = base_vias[vi];
                if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= board.vias.size()) continue;
                const ViaPadstack& vps = board.vias[static_cast<std::size_t>(rv.padstack)];
                const LayerSpan sp = effective_via_span(board, vps);
                if (!via_touches_layer(sp, l)) continue;
                const double vr = 0.5 * std::max(vps.diameter, 1.0);
                Shape s = Shape::circle(rv.pos, vr);
                objs.push_back({s, s.bbox(), static_cast<int>(vi)});
                // Track widest touching same-net wire width on this layer for jumper sizing.
                for (const RoutedWire& w : nr.wires) {
                    if (w.layer != l) continue;
                    for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                        if (dist_point_segment(rv.pos, w.pts[k], w.pts[k + 1]) <= vr + 0.5 * w.width + 2.0) {
                            via_layer_wire_w[vi][l] = std::max(via_layer_wire_w[vi][l], w.width);
                        }
                    }
                }
            }
            if (non_via_cnt == 0 || objs.size() == non_via_cnt) continue;

            std::vector<int> parent(objs.size());
            for (std::size_t i = 0; i < objs.size(); ++i) parent[i] = static_cast<int>(i);
            auto uf_find = [&](int x) {
                while (parent[static_cast<std::size_t>(x)] != x) {
                    parent[static_cast<std::size_t>(x)] =
                        parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
                    x = parent[static_cast<std::size_t>(x)];
                }
                return x;
            };
            for (std::size_t i = 0; i < objs.size(); ++i) {
                for (std::size_t j = i + 1; j < objs.size(); ++j) {
                    if (objs[i].bb.x1 + 2.0 < objs[j].bb.x0 || objs[j].bb.x1 + 2.0 < objs[i].bb.x0 ||
                        objs[i].bb.y1 + 2.0 < objs[j].bb.y0 || objs[j].bb.y1 + 2.0 < objs[i].bb.y0) {
                        continue;
                    }
                    if (dist_shape_shape(objs[i].sh, objs[j].sh) <= 2.0) {
                        const int ra = uf_find(static_cast<int>(i));
                        const int rb = uf_find(static_cast<int>(j));
                        if (ra != rb) parent[static_cast<std::size_t>(rb)] = ra;
                    }
                }
            }
            std::set<int> non_via_roots;
            for (std::size_t i = 0; i < non_via_cnt; ++i) non_via_roots.insert(uf_find(static_cast<int>(i)));
            for (std::size_t i = non_via_cnt; i < objs.size(); ++i) {
                const int r = uf_find(static_cast<int>(i));
                if (non_via_roots.count(r)) {
                    const std::size_t vi = static_cast<std::size_t>(objs[i].via_idx);
                    via_comp[vi][static_cast<std::size_t>(l)] = r;
                    via_layers[vi].push_back(l);
                }
            }
        }

        // Group parallel vias by identical (layer, component) signature across >= 2 layers.
        std::vector<std::vector<std::size_t>> groups;
        std::map<std::vector<std::pair<int, int>>, std::vector<std::size_t>> by_sig;
        for (std::size_t vi = 0; vi < nv; ++vi) {
            std::vector<std::pair<int, int>> sig;
            for (int l = 0; l < nl; ++l) {
                if (via_comp[vi][static_cast<std::size_t>(l)] >= 0) {
                    sig.emplace_back(l, via_comp[vi][static_cast<std::size_t>(l)]);
                }
            }
            if (sig.size() >= 2) {
                by_sig[sig].push_back(vi);
            } else {
                groups.push_back({vi});
            }
        }
        for (auto& [sig, grp] : by_sig) {
            (void)sig;
            groups.push_back(std::move(grp));
        }

        int added_for_net = 0;
        for (const auto& grp : groups) {
            int local_count = static_cast<int>(grp.size());
            if (local_count >= target_vias) continue;

            const std::size_t anchor_vi = grp.front();
            const RoutedVia& anchor = base_vias[anchor_vi];
            if (anchor.padstack < 0 || static_cast<std::size_t>(anchor.padstack) >= board.vias.size()) continue;
            const ViaPadstack& vps = board.vias[static_cast<std::size_t>(anchor.padstack)];
            const double vr = 0.5 * vps.diameter;
            const double dr = resolve_via_drill_um(vps);
            const double min_pitch = std::max({
                vps.diameter + 50.0,
                dr + std::max(route_opt.hole_to_hole_um, 200.0) + 50.0,
            });

            std::vector<int> touch_layers = via_layers[anchor_vi];
            if (touch_layers.size() < 2) {
                const LayerSpan sp = effective_via_span(board, vps);
                touch_layers.clear();
                touch_layers.push_back(std::clamp(sp.from, 0, nl - 1));
                const int bot = std::clamp(sp.to, 0, nl - 1);
                if (bot != touch_layers.front()) touch_layers.push_back(bot);
            }

            // Deterministic candidate lattice around anchor.pos (rings 1..3).
            std::vector<std::pair<double, Vec2>> cands;
            constexpr int kMaxRing = 3;
            for (int ry = -kMaxRing; ry <= kMaxRing; ++ry) {
                for (int rx = -kMaxRing; rx <= kMaxRing; ++rx) {
                    if (rx == 0 && ry == 0) continue;
                    const Vec2 pos{anchor.pos.x + static_cast<double>(rx) * min_pitch,
                                   anchor.pos.y + static_cast<double>(ry) * min_pitch};
                    const double d = norm(pos - anchor.pos);
                    if (d > std::max(3000.0, 3.2 * min_pitch)) continue;
                    cands.push_back({d, pos});
                }
            }
            std::sort(cands.begin(), cands.end(), [](const auto& a, const auto& b) {
                const long long da = std::llround(a.first * 1e3);
                const long long db = std::llround(b.first * 1e3);
                if (da != db) return da < db;
                const long long ya = std::llround(a.second.y * 1e3);
                const long long yb = std::llround(b.second.y * 1e3);
                if (ya != yb) return ya < yb;
                return a.second.x < b.second.x;
            });

            const double base_w = std::max(bn.width > 0.0 ? bn.width : board.default_width, board.default_width);
            for (const auto& [dist, cand] : cands) {
                (void)dist;
                if (local_count >= target_vias) break;

                // Board outline margin pre-check.
                if (!board.boundaries.empty()) {
                    if (!board.inside_outline(cand) || board.dist_to_outline(cand) < edge_clr + vr + 5.0) {
                        continue;
                    }
                }
                // Same-net via spacing pre-check.
                bool too_close_same = false;
                for (const RoutedVia& ov : nr.vias) {
                    if (norm(cand - ov.pos) < min_pitch - 1e-3) {
                        too_close_same = true;
                        break;
                    }
                }
                if (too_close_same) continue;

                // Try full touching-wire width first, then via-diameter fallback width for jumpers.
                bool placed = false;
                for (int w_pass = 0; w_pass < 2 && !placed; ++w_pass) {
                    const std::size_t old_v = nr.vias.size();
                    const std::size_t old_w = nr.wires.size();
                    nr.vias.push_back({anchor.padstack, cand});
                    for (int l : touch_layers) {
                        double jw = base_w;
                        if (const auto wit = via_layer_wire_w[anchor_vi].find(l);
                            wit != via_layer_wire_w[anchor_vi].end() && wit->second > 0.0) {
                            jw = std::max(jw, wit->second);
                        }
                        if (w_pass == 1) {
                            const double fallback_w = std::max(board.default_width, std::min(jw, vps.diameter));
                            if (std::abs(fallback_w - jw) <= 1e-3) {
                                nr.vias.resize(old_v);
                                nr.wires.resize(old_w);
                                jw = -1.0;
                                break;
                            }
                            jw = fallback_w;
                        }
                        nr.wires.push_back({l, jw, {anchor.pos, cand}});
                    }
                    if (nr.vias.size() == old_v) continue;

                    const std::vector<Violation> viols = verify_routes(board, route_result, route_opt);
                    if (viols.size() <= baseline_viols) {
                        ++local_count;
                        ++added_for_net;
                        ++out.vias_added;
                        out.jumper_wires_added += static_cast<int>(nr.wires.size() - old_w);
                        placed = true;
                    } else {
                        nr.vias.resize(old_v);
                        nr.wires.resize(old_w);
                    }
                }
            }
        }

        if (added_for_net > 0) {
            ++out.nets_stitched;
            out.stitched_nets.push_back(net_name);
            out.notes.push_back("parallel via escalation added " + std::to_string(added_for_net) +
                                " DRC-verified transition via(s) on net '" + net_name + "'");
        }
    }
    return out;
}

CopperCurrentCheckResult check_routed_copper_currents(
    const Board& board,
    const RouteResult& route_result,
    const KiCadStackup& stackup,
    const ThermalDcBoard& thermal_board,
    const ThermalDcReport& thermal_report,
    const std::vector<NetCurrentSpec>& net_currents,
    const std::vector<PlaceRouteLoopNetConstraint>& net_constraints,
    const CurrentSizingConfig& sizing_cfg,
    const ThermalDcOptions& dc_opt) {
    CopperCurrentCheckResult out;
    std::vector<std::string> layer_names;
    layer_names.reserve(board.layers.size());
    for (const auto& l : board.layers) layer_names.push_back(l.name);
    const auto layer_coppers = resolve_loop_copper_weights(stackup, layer_names);

    std::map<std::string, const NetThermalDcSummary*> solved_net_map;
    for (const auto& ns : thermal_report.nets) {
        solved_net_map[ns.net] = &ns;
    }
    // Decouple pure real-copper Joule self-heating rise from external component heat
    // when both part heat sources and DC Joule heating are active.
    std::map<std::string, double> joule_rise_by_net;
    if (thermal_report.ok && thermal_report.q_parts_w > 0.0 && thermal_report.q_joule_w > 0.0 &&
        !thermal_report.dc_results.empty()) {
        const std::size_t n_cells = thermal_report.thermal_result.cell_temp_c.size();
        if (n_cells > 0) {
            std::vector<double> total_joule(n_cells, 0.0);
            for (const auto& dc : thermal_report.dc_results) {
                if (dc.cell_joule_w.size() != n_cells) continue;
                for (std::size_t c = 0; c < n_cells; ++c) total_joule[c] += dc.cell_joule_w[c];
            }
            ThermalDcBoard joule_board = thermal_board;
            joule_board.heat_sources.clear();
            const ThermalSolveResult jth = solve_thermal_steady(joule_board, dc_opt, &total_joule);
            if (jth.ok && jth.cell_temp_c.size() == n_cells) {
                for (const auto& dc : thermal_report.dc_results) {
                    if (dc.cell_active.size() != n_cells) continue;
                    double max_rise = 0.0;
                    for (std::size_t c = 0; c < n_cells; ++c) {
                        if (dc.cell_active[c]) {
                            max_rise = std::max(max_rise, jth.cell_temp_c[c] - thermal_board.materials.ambient_c);
                        }
                    }
                    joule_rise_by_net[dc.net] = max_rise;
                }
            }
        }
    }
    std::map<std::string, const PlaceRouteLoopNetConstraint*> constraint_map;
    for (const auto& nc : net_constraints) {
        constraint_map[nc.net] = &nc;
    }

    for (const auto& spec : net_currents) {
        if (spec.net.empty() || !(spec.current_a > 0.0) || !std::isfinite(spec.current_a)) continue;

        CopperCurrentCheckEntry entry;
        entry.net = spec.net;
        entry.from_pin = spec.from_pin;
        entry.to_pin = spec.to_pin;
        entry.design_current_a = spec.current_a;
        entry.allowed_temp_rise_c = (spec.temp_rise_c > 0.0) ? spec.temp_rise_c : sizing_cfg.delta_t_c;
        entry.ambient_temp_c = spec.ambient_temp_c;

        if (const auto cit = constraint_map.find(spec.net); cit != constraint_map.end()) {
            if (cit->second->max_ir_drop_v) entry.max_ir_drop_v = cit->second->max_ir_drop_v;
            if (cit->second->max_temp_rise_c && *cit->second->max_temp_rise_c > 0.0) {
                entry.allowed_temp_rise_c = std::min(entry.allowed_temp_rise_c, *cit->second->max_temp_rise_c);
            }
        }

        auto missed = [&](double actual, double limit, const char* unit, const std::string& reason) {
            if (!entry.failure_reason.empty()) entry.failure_reason += "; ";
            entry.failure_reason += reason;
            out.unmet.push_back({unmet_requirement_kind_name(UnmetRequirementKind::CopperCurrent),
                                 spec.net, reason, actual, limit, std::abs(actual - limit), unit});
        };
        const int ni = board.net_index(spec.net);
        if (ni < 0 || static_cast<std::size_t>(ni) >= route_result.nets.size()) {
            entry.passed = false;
            missed(0, spec.current_a, "A", "net '" + spec.net + "' not found on board");
            out.entries.push_back(std::move(entry));
            ++out.checked_count;
            ++out.failed_count;
            out.all_passed = false;
            continue;
        }

        const Net& bn = board.nets[static_cast<std::size_t>(ni)];
        const NetRoute& nr = route_result.nets[static_cast<std::size_t>(ni)];
        entry.target_width_um = bn.width;
        entry.routed_complete = nr.complete();

        CurrentSizingConfig cfg = sizing_cfg;
        cfg.delta_t_c = entry.allowed_temp_rise_c;
        cfg.ambient_temp_c = entry.ambient_temp_c;

        // 1. Inspect every routed segment at the actual copper thickness of its layer.
        double min_w = std::numeric_limits<double>::infinity();
        double max_w = 0.0;
        double worst_seg_amp = std::numeric_limits<double>::infinity();
        double worst_layer_req_w = 0.0;
        std::string narrowest_layer;
        double narrowest_thick = kDefaultOuterThicknessUm;

        for (const auto& w : nr.wires) {
            if (w.pts.size() < 2 || layer_coppers.empty()) continue;
            const int li = std::clamp(w.layer, 0, static_cast<int>(layer_coppers.size()) - 1);
            const auto& lc = layer_coppers[static_cast<std::size_t>(li)];
            const TraceSizingResult amp_r = ampacity_a(w.width, lc.thickness_um, lc.is_outer, cfg);
            const TraceSizingResult req_r =
                required_width_um(spec.current_a, lc.thickness_um, lc.is_outer, cfg);
            const double seg_amp = amp_r.resolved ? amp_r.current_a : 0.0;
            const double seg_req_w = req_r.resolved ? req_r.width_um : w.width;

            if (w.width > max_w) max_w = w.width;
            if (seg_amp < worst_seg_amp - kEps ||
                (std::abs(seg_amp - worst_seg_amp) <= kEps && w.width < min_w)) {
                worst_seg_amp = seg_amp;
                narrowest_layer = lc.layer_name;
                narrowest_thick = lc.thickness_um;
            }
            if (w.width < min_w) min_w = w.width;
            if (seg_req_w > worst_layer_req_w) worst_layer_req_w = seg_req_w;
        }

        const bool has_wires = std::isfinite(min_w);
        entry.min_routed_width_um = has_wires ? min_w : 0.0;
        entry.max_routed_width_um = max_w;
        entry.narrowest_layer = narrowest_layer;
        entry.narrowest_layer_thickness_um = has_wires ? narrowest_thick : 0.0;
        entry.min_segment_ampacity_a = has_wires ? worst_seg_amp : 0.0;
        entry.layer_required_width_um = worst_layer_req_w;

        // 2. Inspect routed plated via barrels against design current.
        entry.via_count = static_cast<int>(nr.vias.size());
        if (!nr.vias.empty()) {
            double min_via_amp = std::numeric_limits<double>::infinity();
            int max_req_vias = 0;
            for (const auto& rv : nr.vias) {
                if (rv.padstack < 0 || static_cast<std::size_t>(rv.padstack) >= board.vias.size()) continue;
                const ViaPadstack& vp = board.vias[static_cast<std::size_t>(rv.padstack)];
                const LayerSpan sp = effective_via_span(board, vp);
                const int top_l = std::clamp(sp.from, 0, static_cast<int>(board.layers.size()) - 1);
                const int bot_l = std::clamp(sp.to, 0, static_cast<int>(board.layers.size()) - 1);
                const ViaBarrelSpec vbs = make_via_barrel_spec(
                    stackup,
                    board.layers[static_cast<std::size_t>(top_l)].name,
                    board.layers[static_cast<std::size_t>(bot_l)].name,
                    resolve_via_drill_um(vp),
                    thermal_board.materials.via_plating_um);
                const ViaCountResult vcr = required_via_count(spec.current_a, vbs, cfg, 0.85);
                if (vcr.resolved) {
                    min_via_amp = std::min(min_via_amp, vcr.per_via_ampacity_a);
                    max_req_vias = std::max(max_req_vias, vcr.required_vias);
                }
            }
            if (std::isfinite(min_via_amp)) {
                entry.per_via_ampacity_a = min_via_amp;
                entry.required_via_count = max_req_vias;
            }
        }

        // 3. Extract real-copper coupled solver & min-cut bottleneck metrics.
        std::optional<BottleneckResult> bottleneck;
        if (const auto sit = solved_net_map.find(spec.net); sit != solved_net_map.end()) {
            const NetThermalDcSummary& ns = *sit->second;
            entry.voltage_drop_v = ns.voltage_drop_v;
            entry.effective_resistance_ohm = ns.effective_resistance_ohm;
            entry.total_joule_w = ns.total_joule_w;
            entry.max_current_density_a_mm2 = ns.max_current_density_a_mm2;
            entry.hottest_copper_c = ns.hottest_point_c;
            if (const auto jit = joule_rise_by_net.find(spec.net); jit != joule_rise_by_net.end()) {
                entry.copper_temp_rise_c = jit->second;
            } else {
                entry.copper_temp_rise_c = std::max(0.0, ns.hottest_point_c - thermal_board.materials.ambient_c);
            }
            bottleneck = ns.bottleneck;
        }

        // Run explicit per-connection or per-net min-cut bottleneck if not already present or
        // if this entry specifies explicit (from_pin, to_pin) endpoints.
        if (entry.routed_complete && (!bottleneck.has_value() || !spec.from_pin.empty())) {
            std::vector<PadRef> src_pads;
            std::vector<PadRef> dst_pads;
            resolve_net_source_sink_pads(board, ni, spec, nullptr, src_pads, dst_pads);
            if (!src_pads.empty() && !dst_pads.empty()) {
                ThermalDcOptions bopt = dc_opt;
                bopt.ipc2152_delta_t_c = entry.allowed_temp_rise_c;
                bottleneck = find_current_bottleneck(
                    thermal_board, spec.net, src_pads, dst_pads, spec.current_a, bopt);
            }
        }

        if (bottleneck && bottleneck->ok) {
            entry.solver_connected = bottleneck->connected;
            entry.min_cross_section_mm2 = bottleneck->min_cross_section_mm2;
            entry.equivalent_width_um = bottleneck->equivalent_width_um;
            entry.bottleneck_required_width_um = bottleneck->required_width_um;
            entry.bottleneck_ampacity_a = bottleneck->estimated_ampacity_a;
            entry.bottleneck_kind = bottleneck_primitive_kind_name(bottleneck->primary_kind);
            if (bottleneck->bottleneck_layer >= 0 &&
                static_cast<std::size_t>(bottleneck->bottleneck_layer) < layer_names.size()) {
                entry.bottleneck_layer = layer_names[static_cast<std::size_t>(bottleneck->bottleneck_layer)];
            }
            entry.bottleneck_pos_um = bottleneck->bottleneck_pos_um;
        }

        // Plane preference telemetry.
        PlanePreferenceInput ppi;
        ppi.max_branch_current_a = spec.current_a;
        ppi.required_trace_width_um = std::max(entry.layer_required_width_um, entry.bottleneck_required_width_um);
        ppi.pad_count = static_cast<int>(bn.pads.size());
        ppi.board_default_width_um = board.default_width;
        const PlanePreferenceResult ppr = should_prefer_plane(ppi);
        entry.prefer_plane = ppr.resolved && ppr.prefer_plane;

        // 4. Evaluate pass/fail against real copper & compute recommended escalation width.
        double rec_w = std::max(entry.target_width_um, entry.layer_required_width_um);

        if (!entry.routed_complete) {
            missed(nr.connections_routed, nr.connections, "count",
                   "net is not completely routed (" +
                   std::to_string(nr.connections_routed) + "/" +
                   std::to_string(nr.connections) + ")");
        } else if (!entry.solver_connected) {
            missed(0, spec.current_a, "A",
                   "real-copper bottleneck analyzer found no connected copper path");
        } else {
            if (has_wires && entry.min_segment_ampacity_a + 1e-6 < spec.current_a) {
                missed(entry.min_segment_ampacity_a, spec.current_a, "A",
                       "segment width " + fmt_num(entry.min_routed_width_um, 1) +
                       " um on " + entry.narrowest_layer + " (" +
                       fmt_num(entry.narrowest_layer_thickness_um, 1) +
                       " um Cu) has ampacity " + fmt_num(entry.min_segment_ampacity_a, 3) +
                       " A < design " + fmt_num(spec.current_a, 3) + " A");
                rec_w = std::max(rec_w, entry.layer_required_width_um);
            }
            if (entry.bottleneck_ampacity_a > 0.0 && entry.bottleneck_ampacity_a + 1e-6 < spec.current_a) {
                missed(entry.bottleneck_ampacity_a, spec.current_a, "A",
                       "real-copper min-cut bottleneck (" + entry.bottleneck_kind +
                       ", eq width " + fmt_num(entry.equivalent_width_um, 1) +
                       " um) ampacity " + fmt_num(entry.bottleneck_ampacity_a, 3) +
                       " A < design " + fmt_num(spec.current_a, 3) + " A");
                rec_w = std::max(rec_w, entry.bottleneck_required_width_um);
            }
            if (entry.copper_temp_rise_c > entry.allowed_temp_rise_c + 1e-4) {
                missed(entry.copper_temp_rise_c, entry.allowed_temp_rise_c, "C",
                       "real-copper temperature rise " + fmt_num(entry.copper_temp_rise_c, 2) +
                       " C exceeds allowed " + fmt_num(entry.allowed_temp_rise_c, 2) + " C");
                const double scale =
                    (entry.allowed_temp_rise_c > 0.1)
                        ? (entry.copper_temp_rise_c / entry.allowed_temp_rise_c) * 1.15
                        : 1.5;
                rec_w = std::max(rec_w, std::max(entry.min_routed_width_um, entry.target_width_um) * scale);
            }
            if (entry.max_ir_drop_v && entry.voltage_drop_v > *entry.max_ir_drop_v + 1e-9) {
                missed(entry.voltage_drop_v * 1000, *entry.max_ir_drop_v * 1000, "mV",
                       "real-copper IR drop " + fmt_num(entry.voltage_drop_v * 1000.0, 2) +
                       " mV exceeds limit " + fmt_num(*entry.max_ir_drop_v * 1000.0, 2) + " mV");
                const double scale =
                    (*entry.max_ir_drop_v > 1e-6)
                        ? (entry.voltage_drop_v / *entry.max_ir_drop_v) * 1.15
                        : 1.5;
                rec_w = std::max(rec_w, std::max(entry.min_routed_width_um, entry.target_width_um) * scale);
            }
            if (entry.via_count > 0 && entry.required_via_count > entry.via_count) {
                missed(entry.via_count, entry.required_via_count, "count",
                       "via barrel count " + std::to_string(entry.via_count) +
                       " < required " + std::to_string(entry.required_via_count) +
                       " for " + fmt_num(spec.current_a, 3) + " A");
            }
        }

        if (entry.failure_reason.empty()) {
            entry.passed = true;
            entry.recommended_width_um = entry.target_width_um;
            ++out.passed_count;
        } else {
            entry.passed = false;
            entry.recommended_width_um = rec_w;
            ++out.failed_count;
            out.all_passed = false;
        }

        ++out.checked_count;
        out.entries.push_back(std::move(entry));
    }

    return out;
}

// ---------------------------------------------------------------------------
// Closed-loop place -> route -> solve -> verify driver
// ---------------------------------------------------------------------------

namespace {

double polygon_abs_area_kd(const std::vector<Vec2>& poly) {
    if (poly.size() < 3) return 0.0;
    double a2 = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2& p0 = poly[i];
        const Vec2& p1 = poly[(i + 1) % poly.size()];
        a2 += p0.x * p1.y - p1.x * p0.y;
    }
    return std::abs(0.5 * a2);
}

double zone_area_um2_kd(const PlacementKeepout& area) {
    double a = polygon_abs_area_kd(area.outline_um);
    for (const auto& cut : area.cutouts_um) a -= polygon_abs_area_kd(cut);
    return std::max(0.0, a);
}

bool point_strictly_in_zone_kd(Vec2 p, const PlacementKeepout& area) {
    if (area.outline_um.size() < 3) return false;
    if (!point_in_polygon(p, area.outline_um)) return false;
    if (dist_point_polyline_closed(p, area.outline_um) <= 1e-3) return false;
    for (const auto& cut : area.cutouts_um) {
        if (cut.size() >= 3 && point_in_polygon(p, cut)) return false;
    }
    return true;
}

bool segments_strictly_cross_kd(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    auto cross = [](Vec2 u, Vec2 v, Vec2 w) {
        return (v.x - u.x) * (w.y - u.y) - (v.y - u.y) * (w.x - u.x);
    };
    const double o1 = cross(a, b, c);
    const double o2 = cross(a, b, d);
    const double o3 = cross(c, d, a);
    const double o4 = cross(c, d, b);
    return ((o1 > 1e-6 && o2 < -1e-6) || (o1 < -1e-6 && o2 > 1e-6)) &&
           ((o3 > 1e-6 && o4 < -1e-6) || (o3 < -1e-6 && o4 > 1e-6));
}

bool poly_overlaps_zone_kd(const std::vector<Vec2>& poly, const PlacementKeepout& area) {
    if (poly.size() < 3 || area.outline_um.size() < 3) return false;
    Box pb;
    Vec2 cen{0.0, 0.0};
    for (const Vec2& p : poly) {
        pb.add(p);
        cen.x += p.x;
        cen.y += p.y;
    }
    cen.x /= static_cast<double>(poly.size());
    cen.y /= static_cast<double>(poly.size());

    if (pb.x1 <= area.bbox_um.x0 + 1e-3 || pb.x0 >= area.bbox_um.x1 - 1e-3 ||
        pb.y1 <= area.bbox_um.y0 + 1e-3 || pb.y0 >= area.bbox_um.y1 - 1e-3) {
        return false;
    }
    if (point_in_polygon(cen, poly) && point_strictly_in_zone_kd(cen, area)) return true;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % poly.size()];
        if (point_strictly_in_zone_kd(a, area)) return true;
        if (point_strictly_in_zone_kd({0.5 * (a.x + b.x), 0.5 * (a.y + b.y)}, area)) return true;
    }
    for (const Vec2& v : area.outline_um) {
        if (point_in_polygon(v, poly) && dist_point_polyline_closed(v, poly) > 1e-3) return true;
    }
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const Vec2& a = poly[i];
        const Vec2& b = poly[(i + 1) % poly.size()];
        for (std::size_t j = 0; j < area.outline_um.size(); ++j) {
            const Vec2& c = area.outline_um[j];
            const Vec2& d = area.outline_um[(j + 1) % area.outline_um.size()];
            if (segments_strictly_cross_kd(a, b, c, d)) return true;
        }
    }
    return false;
}

bool part_inside_rule_area_kd(const PlacementPart& part, const PlacementKeepout& area) {
    if (!area.applies_to_side(part.side)) return false;
    if (area.outline_um.size() < 3) return false;
    const PlacementCourtyard& cy = part.active_courtyard();
    if (!cy.polygons_world.empty()) {
        for (const auto& ring : cy.polygons_world) {
            if (poly_overlaps_zone_kd(ring, area)) return true;
        }
        return false;
    }
    if (!cy.bbox_um.empty()) {
        const std::vector<Vec2> ring = {
            {cy.bbox_um.x0, cy.bbox_um.y0},
            {cy.bbox_um.x1, cy.bbox_um.y0},
            {cy.bbox_um.x1, cy.bbox_um.y1},
            {cy.bbox_um.x0, cy.bbox_um.y1},
        };
        return poly_overlaps_zone_kd(ring, area);
    }
    return point_strictly_in_zone_kd({part.x_um, part.y_um}, area);
}

std::string normalize_rule_area_source(PlacementRuleAreaSource type, const std::string& src) {
    if (type != PlacementRuleAreaSource::Sheet) return src;
    if (src.empty()) return "/";
    return src.back() == '/' ? src : (src + "/");
}

std::string rule_area_label(const PlacementKeepout& area) {
    if (!area.name.empty()) return area.name;
    if (!area.uuid.empty()) return area.uuid;
    return std::string(placement_rule_area_source_name(area.placement_source_type)) + ":" + area.placement_source;
}

std::vector<const PlacementKeepout*> active_placement_rule_areas(const PlacementBoard& placement) {
    std::vector<const PlacementKeepout*> out;
    for (const auto& ko : placement.keepouts) {
        if (ko.is_placement_rule_area) out.push_back(&ko);
    }
    std::stable_sort(out.begin(), out.end(), [](const PlacementKeepout* a, const PlacementKeepout* b) {
        const std::string na = rule_area_label(*a);
        const std::string nb = rule_area_label(*b);
        if (na != nb) return na < nb;
        if (a->uuid != b->uuid) return a->uuid < b->uuid;
        if (a->placement_source_type != b->placement_source_type) {
            return static_cast<int>(a->placement_source_type) < static_cast<int>(b->placement_source_type);
        }
        return a->placement_source < b->placement_source;
    });
    return out;
}

bool part_has_thru_hole_pad(const PlacementPart& part) {
    for (const auto& pad : part.pads) {
        if (pad.pad_type == "thru_hole") return true;
    }
    return false;
}

std::optional<PlacementRuleAreaReport> compile_placement_rule_areas(
    const PlacementBoard& placement,
    const FloorplanSpec& user_fp,
    RuleAreasMode mode,
    bool allow_side_flip,
    FloorplanSpec& out_effective_fp) {
    out_effective_fp = user_fp;
    const auto areas = active_placement_rule_areas(placement);
    if (areas.empty() || mode == RuleAreasMode::Off) return std::nullopt;

    PlacementRuleAreaReport rep;
    rep.mode = mode;

    // Explicit floorplan blocks have priority over board placement rule areas.
    std::set<std::string> user_claimed;
    for (const auto& blk : user_fp.blocks) {
        for (const auto& part : placement.parts) {
            if (!part.reference.empty() &&
                floorplan_block_selects(blk, part.reference, part.sheetname, part.group_names,
                                        part.component_classes)) {
                user_claimed.insert(part.reference);
            }
        }
    }

    // Detect duplicate sources across active placement rule areas.
    std::map<std::pair<PlacementRuleAreaSource, std::string>, std::vector<std::string>> by_source;
    for (const auto* area : areas) {
        const std::string norm = normalize_rule_area_source(area->placement_source_type, area->placement_source);
        by_source[{area->placement_source_type, norm}].push_back(rule_area_label(*area));
    }
    for (const auto& [key, names] : by_source) {
        if (names.size() < 2) continue;
        std::string joined;
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (i > 0) joined += ", ";
            joined += names[i];
        }
        PlacementRuleAreaNote note;
        note.type = "duplicate_source";
        note.area = joined;
        note.source_type = placement_rule_area_source_name(key.first);
        note.source = key.second;
        note.detail = "two or more placement rule areas share " + note.source_type + " '" + key.second +
                      "': " + joined;
        rep.notes.push_back(std::move(note));
    }

    std::set<std::string> used_block_names;
    for (const auto& b : out_effective_fp.blocks) used_block_names.insert(b.name);

    for (const auto* area : areas) {
        PlacementRuleAreaEntry entry;
        entry.name = rule_area_label(*area);
        entry.uuid = area->uuid;
        entry.source_type = placement_rule_area_source_name(area->placement_source_type);
        entry.source = area->placement_source;
        entry.mode = rule_areas_mode_name(mode);

        const bool front = area->applies_to_side(PlacementSide::Front);
        const bool back = area->applies_to_side(PlacementSide::Back);
        PlacerSidePreference side_pref = PlacerSidePreference::Any;
        if (front && !back) {
            side_pref = PlacerSidePreference::Front;
            entry.side = "front";
        } else if (!front && back) {
            side_pref = PlacerSidePreference::Back;
            entry.side = "back";
        } else if (front && back) {
            side_pref = PlacerSidePreference::Any;
            entry.side = "both";
        } else {
            side_pref = PlacerSidePreference::Any;
            entry.side = "none";
        }

        const double area_um2 = zone_area_um2_kd(*area);
        entry.area_mm2 = area_um2 / 1e6;

        std::vector<const PlacementPart*> matched_ptrs;
        std::set<std::string> matched_refs;
        std::set<std::string> outside_refs;
        for (const auto& part : placement.parts) {
            if (part.reference.empty()) continue;
            if (!area->matches_placement_part(part)) continue;
            matched_ptrs.push_back(&part);
            matched_refs.insert(part.reference);
            if (!part_inside_rule_area_kd(part, *area)) outside_refs.insert(part.reference);
        }
        entry.matched_parts.assign(matched_refs.begin(), matched_refs.end());
        entry.outside_parts.assign(outside_refs.begin(), outside_refs.end());

        if (entry.matched_parts.empty()) {
            PlacementRuleAreaNote note;
            note.type = "no_matching_parts";
            note.area = entry.name;
            note.source_type = entry.source_type;
            note.source = entry.source;
            note.detail = "placement rule area '" + entry.name + "' (" + entry.source_type + " '" +
                          entry.source + "') matches no parts";
            rep.notes.push_back(std::move(note));
            rep.areas.push_back(std::move(entry));
            continue;
        }

        std::vector<std::string> active_refs;
        for (const std::string& ref : entry.matched_parts) {
            if (user_claimed.contains(ref)) entry.overridden_parts.push_back(ref);
            else active_refs.push_back(ref);
        }
        if (active_refs.empty()) {
            entry.overridden_by_floorplan = true;
            rep.areas.push_back(std::move(entry));
            continue;
        }

        // Check area capacity against assigned parts' courtyards.
        const Box ab = area->bbox_um;
        const double aw = ab.empty() ? 0.0 : (ab.x1 - ab.x0);
        const double ah = ab.empty() ? 0.0 : (ab.y1 - ab.y0);
        double front_req_um2 = 0.0;
        double back_req_um2 = 0.0;
        double flex_req_um2 = 0.0;
        double sum_req_um2 = 0.0;
        bool single_too_large = false;
        const std::set<std::string> active_set(active_refs.begin(), active_refs.end());
        for (const auto* part : matched_ptrs) {
            if (!active_set.contains(part->reference)) continue;
            const Box cy = compute_local_courtyard_yup(*part);
            const double pw = cy.x1 - cy.x0;
            const double ph = cy.y1 - cy.y0;
            const double p_area = pw * ph;
            sum_req_um2 += p_area;
            const bool fits_0 = (pw <= aw + 1e-3 && ph <= ah + 1e-3);
            const bool fits_90 = (ph <= aw + 1e-3 && pw <= ah + 1e-3);
            if ((!fits_0 && !fits_90) || p_area > area_um2 + 1e-3) single_too_large = true;
            if (part_has_thru_hole_pad(*part)) {
                front_req_um2 += p_area;
                back_req_um2 += p_area;
            } else if (side_pref == PlacerSidePreference::Front) {
                front_req_um2 += p_area;
            } else if (side_pref == PlacerSidePreference::Back) {
                back_req_um2 += p_area;
            } else if (allow_side_flip && !part->locked) {
                flex_req_um2 += p_area;
            } else if (part->side == PlacementSide::Front) {
                front_req_um2 += p_area;
            } else {
                back_req_um2 += p_area;
            }
        }
        entry.required_area_mm2 = sum_req_um2 / 1e6;
        const double total_cap_um2 =
            (side_pref == PlacerSidePreference::Any) ? (2.0 * area_um2) : area_um2;
        const bool too_small =
            single_too_large || (area_um2 <= 1e-3) ||
            (front_req_um2 > area_um2 + 1e-3) || (back_req_um2 > area_um2 + 1e-3) ||
            (front_req_um2 + back_req_um2 + flex_req_um2 > total_cap_um2 + 1e-3);
        if (too_small) {
            PlacementRuleAreaNote note;
            note.type = "area_too_small";
            note.area = entry.name;
            note.source_type = entry.source_type;
            note.source = entry.source;
            note.detail = "placement rule area '" + entry.name + "' (" + fmt_num(entry.area_mm2, 3) +
                          " mm^2) is too small for its " + std::to_string(active_refs.size()) +
                          " assigned part(s) (need at least " + fmt_num(entry.required_area_mm2, 3) +
                          " mm^2)";
            rep.notes.push_back(std::move(note));
        }

        // Convert polygon (KiCad Y-down -> Placer Y-up) and build one FloorplanBlock.
        std::string bname = "__kr_ra_" + entry.name;
        for (int suffix = 2; used_block_names.contains(bname); ++suffix) {
            bname = "__kr_ra_" + entry.name + "_" + std::to_string(suffix);
        }
        used_block_names.insert(bname);
        entry.block_name = bname;

        FloorplanBlock blk;
        blk.name = bname;
        blk.domain = "rule_area";
        blk.refs = active_refs;
        blk.from_rule_area = true;
        blk.preferred_side = side_pref;
        blk.cohesion_weight = 1.0;
        blk.region_weight = 1.5;

        if (area->outline_um.size() >= 3 && area_um2 > 1e-3) {
            std::vector<Vec2> poly_yup = flip_poly_y(area->outline_um);
            std::vector<std::vector<Vec2>> cuts_yup;
            for (const auto& cut : area->cutouts_um) {
                if (cut.size() >= 3) cuts_yup.push_back(flip_poly_y(cut));
            }
            const Box bb_yup = flip_box_y(area->bbox_um);
            const FloorplanBox fp_box{bb_yup.x0, bb_yup.y0, bb_yup.x1, bb_yup.y1};
            if (mode == RuleAreasMode::Soft) {
                blk.target_polygon_um = std::move(poly_yup);
                blk.target_cutouts_um = std::move(cuts_yup);
                blk.target_box_um = fp_box;
                blk.hard_side = false;
            } else {
                blk.hard_fence_polygon_um = std::move(poly_yup);
                blk.hard_fence_cutouts_um = std::move(cuts_yup);
                blk.hard_fence_um = fp_box;
                blk.hard_fence_exclusive = false;
                blk.hard_side = (side_pref != PlacerSidePreference::Any);
            }
        }
        out_effective_fp.blocks.push_back(std::move(blk));
        rep.areas.push_back(std::move(entry));
    }

    return rep;
}

void refresh_rule_area_outside_parts(const PlacementBoard& placed, PlacementRuleAreaReport& report) {
    const auto areas = active_placement_rule_areas(placed);
    for (std::size_t i = 0; i < report.areas.size() && i < areas.size(); ++i) {
        const auto* area = areas[i];
        auto& entry = report.areas[i];
        std::set<std::string> outside;
        for (const auto& part : placed.parts) {
            if (part.reference.empty()) continue;
            if (!area->matches_placement_part(part)) continue;
            if (!part_inside_rule_area_kd(part, *area)) outside.insert(part.reference);
        }
        entry.outside_parts.assign(outside.begin(), outside.end());
    }
}

struct PreparedPlacement {
    std::optional<CurrentInferReport> currents;
    std::vector<NetCurrentSpec> net_specs;
    std::vector<ThermalPartSpec> part_specs;
    std::optional<RegionInferReport> regions;
    DecouplingFacts decoupling;
    DecouplingPlan critical;
    std::optional<FloorplanSignals> signals;
    std::string svg;
};

PreparedPlacement prepare_placement(const KiCadPcb& pcb, const PlacementBoard& placement,
                                    const PlaceRouteLoopOptions& options,
                                    const FloorplanSpec& active_floorplan,
                                    PlaceRouteLoopAssumptions& assumptions, bool draw,
                                    bool need_regions = false) {
    // 2. Circuit current & power inference (Item 44) + PartDataCache (Item 43).
    PreparedPlacement data;
    const PlacementIdentityTable ids = build_placement_identities(placement);
    assumptions.identity_notes = ids.identity_notes;

    auto filter_current_ref = [&](const std::string& ref, const std::string& context) -> bool {
        if (ref.empty()) return true;
        const PartMatch m = ids.resolve(ref);
        if (m.kind == PartMatchKind::Ambiguous) {
            append_unique_note(
                assumptions.ambiguous_rules,
                context + " names shared reference '" + ref +
                    "' (ambiguous; applied to no part; conflicting UUIDs: " +
                    format_uuid_list(m.match_uuids) + ")");
            return false;
        }
        return true;
    };

    CurrentInferOptions safe_infer_opt = options.current_infer_options;
    {
        std::vector<InferCurrentOverride> kept_cur;
        kept_cur.reserve(safe_infer_opt.current_overrides.size());
        for (const auto& ov : safe_infer_opt.current_overrides) {
            const bool ok_from = filter_current_ref(ov.from_ref, "Current override for net '" + ov.net_name + "'");
            const bool ok_to = filter_current_ref(ov.to_ref, "Current override for net '" + ov.net_name + "'");
            if (ok_from && ok_to) kept_cur.push_back(ov);
        }
        safe_infer_opt.current_overrides = std::move(kept_cur);

        std::vector<InferPowerOverride> kept_pwr;
        kept_pwr.reserve(safe_infer_opt.power_overrides.size());
        for (const auto& ov : safe_infer_opt.power_overrides) {
            if (filter_current_ref(ov.part_ref, "Heat override")) kept_pwr.push_back(ov);
        }
        safe_infer_opt.power_overrides = std::move(kept_pwr);
    }

    std::vector<NetCurrentSpec> safe_net_currents;
    safe_net_currents.reserve(options.net_currents.size());
    for (const auto& nc : options.net_currents) {
        const std::string fp = nc.from_pin.empty() ? std::string() : extract_pin_spec_part(nc.from_pin);
        const std::string tp = nc.to_pin.empty() ? std::string() : extract_pin_spec_part(nc.to_pin);
        const bool ok_from = filter_current_ref(fp, "Current rule for net '" + nc.net + "'");
        const bool ok_to = filter_current_ref(tp, "Current rule for net '" + nc.net + "'");
        if (ok_from && ok_to) safe_net_currents.push_back(nc);
    }

    auto& infer_report = data.currents;
    if (options.enable_current_inference) {
        InferCircuitBoard icb = build_infer_circuit_from_kicad_pcb(pcb);
        infer_report = infer_circuit_currents(icb, safe_infer_opt);
    }

    data.net_specs = merge_net_currents(
        infer_report ? &(*infer_report) : nullptr,
        safe_net_currents,
        options.current_sizing_config.delta_t_c,
        options.thermal_materials.ambient_c);

    data.part_specs = merge_part_thermal_specs(
        pcb,
        placement,
        options.part_data_cache,
        infer_report ? &(*infer_report) : nullptr,
        options.part_thermal_specs,
        options.thermal_materials.ambient_c,
        assumptions);

    // 3. Functional region inference (Item 47) when placement is active.
    // The decoupling rule needs only the capacitors and the supply pins of the report.
    if ((options.enable_region_inference || options.place_decoupling || options.decap_limits) &&
        (draw || need_regions || options.placement_mode != PlacementMode::Off)) {
        InferBoard ib = build_infer_board_from_kicad_pcb(pcb, options.design_rules ? &*options.design_rules : nullptr);
        ib.floorplan = to_infer_floorplan_hint(active_floorplan, placement);
        // Enrich InferBoard with resolved part powers (unique references only) and net currents.
        std::map<std::string, double> pwr_map;
        for (const auto& power : assumptions.operating_power) {
            if (power.watts && ids.resolve(power.ref).kind == PartMatchKind::Unique) {
                pwr_map[power.ref] = *power.watts;
            }
        }
        for (auto& part : ib.parts) {
            if (const auto it = pwr_map.find(part.refdes); it != pwr_map.end()) {
                part.power_diss_w = it->second;
            }
        }
        std::map<std::string, double> cur_map;
        for (const auto& nc : data.net_specs) {
            cur_map[nc.net] = std::max(cur_map[nc.net], nc.current_a);
        }
        for (auto& net : ib.nets) {
            if (const auto it = cur_map.find(net.name); it != cur_map.end()) {
                net.current_a = it->second;
            }
        }
        data.regions = discover_functional_regions(ib, options.region_infer_options);
        data.decoupling = data.regions->decoupling_facts;
        data.regions->input_signals = floorplan_signals(placement, ib, &*data.regions);
        if (draw) data.svg = format_floorplan_svg(placement, ib, *data.regions, active_floorplan,
                                                   options.draw_floorplan_signals);
        add_critical_pin_rules(data.critical, ib, options.pin_classes, active_floorplan.pin_rules);
        data.signals = std::move(data.regions->input_signals);
        if (!options.enable_region_inference) data.regions.reset();
    } else if (options.placement_mode != PlacementMode::Off) {
        // Uniform placement weights do not need region discovery.
        const auto ib = build_infer_board_from_kicad_pcb(pcb, options.design_rules ? &*options.design_rules : nullptr);
        add_critical_pin_rules(data.critical, ib, options.pin_classes, active_floorplan.pin_rules);
        data.signals = floorplan_signals(placement, ib, nullptr);
    }
    return data;
}

void add_decoupling_plan(FloorplanSpec& floorplan, const PlaceRouteLoopOptions& options,
                         std::size_t protected_block_count,
                         const PlacerBoard& board, const DecouplingFacts& facts,
                         const ResolvedBoardDesignRules& rules, const DecouplingPlan& critical) {
    if (options.placement_mode == PlacementMode::Off) return;
    auto& plan = floorplan.decoupling;
    if (options.place_decoupling) {
        const double escape_um = rules.default_via_dia_um + 2.0 * rules.default_clearance_um;
        plan = assign_decoupling_capacitors(board, facts, options.floorplan, options.decoupling_loops, escape_um);
    }
    if (critical.enabled) {
        plan.enabled = true;
        plan.skipped.insert(plan.skipped.end(), critical.skipped.begin(), critical.skipped.end());
        for (const auto& rule : critical.rules) {
            std::erase_if(plan.rules, [&](const auto& r) { return r.pin_class.empty() && r.cap_ref == rule.cap_ref; });
            plan.rules.push_back(rule);
        }
    }

    // Move each capacitor to the inferred block of its IC. In a different block, the distance between
    // the blocks pushes it away from the pin. User and rule-area blocks come first and do not change.
    const auto first = floorplan.blocks.begin() + static_cast<std::ptrdiff_t>(protected_block_count);
    const auto block_of = [&](const std::string& ref) {
        return std::find_if(first, floorplan.blocks.end(), [&](const FloorplanBlock& block) {
            return std::find(block.refs.begin(), block.refs.end(), ref) != block.refs.end();
        });
    };
    for (const DecouplingRule& rule : floorplan.decoupling.rules) {
        if (!rule.pin_class.empty()) continue;
        const auto from = block_of(rule.cap_ref);
        const auto to = block_of(rule.ic_ref);
        if (rule.weight <= 0.0 || from == to) continue;
        // A block must keep one part, because the block distances can name it.
        if (from != floorplan.blocks.end() && from->refs.size() > 1) std::erase(from->refs, rule.cap_ref);
        if (to != floorplan.blocks.end()) to->refs.push_back(rule.cap_ref);
    }
}

void add_layout_plan(FloorplanSpec& floorplan, const PlaceRouteLoopOptions& options, const KiCadPcb& pcb,
                     const PlacementBoard& placement, const PlacerBoard& board) {
    if (!options.layout_templates || options.placement_mode == PlacementMode::Off) return;
    floorplan.layout = build_layout_plan(board, layout_part_facts(pcb, placement), *options.layout_templates);
    // The datasheet gives the position of these capacitors. The general rule must not move them.
    DecouplingPlan& decoupling = floorplan.decoupling;
    for (const LayoutTarget& target : floorplan.layout.targets) {
        const bool critical = std::any_of(decoupling.rules.begin(), decoupling.rules.end(),
            [&](const auto& r) { return r.cap_ref == target.part_ref && !r.pin_class.empty(); });
        const auto erased = std::erase_if(decoupling.rules, [&](const DecouplingRule& r) { return r.cap_ref == target.part_ref; });
        if (erased) decoupling.skipped.push_back({target.part_ref, "the datasheet layout of " + target.ic_ref + (critical ? " has the part" : " has the capacitor")});
    }
}

const char* floorplan_source_from_region(RegionSource source) {
    switch (source) {
        case RegionSource::Floorplan: return "user";
        case RegionSource::KiCadGroup: return "kicad_group";
        case RegionSource::Sheet: return "sheet";
        case RegionSource::NetlistCluster: return "inferred";
    }
    return "inferred";
}

void sort_unique_strings(std::vector<std::string>& items) {
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
}

std::string unique_clear_block_name(const std::string& base, const std::set<std::string>& used) {
    const std::string seed = base.empty() ? "block" : base;
    if (!used.count(seed)) return seed;
    for (int k = 2;; ++k) {
        std::string cand = seed + "_" + std::to_string(k);
        if (!used.count(cand)) return cand;
    }
}

// Build a canonical, editable schema_version = 1 floorplan from user input + inferred regions
// (plan item 347). Never writes a position or box derived from a movable part (plan item 46).
// Refuses to emit a file if any active rule cannot be held without loss (Kill criterion).
FloorplanExportResult build_editable_floorplan(
    const PlacementBoard& placement,
    const KiCadPcb& pcb,
    const PlaceRouteLoopOptions& options,
    const RegionInferReport* regions,
    const DecouplingFacts& decoupling,
    const ResolvedBoardDesignRules& br) {
    FloorplanExportResult res;
    if (!options.enable_region_inference || regions == nullptr) {
        res.unrepresentable_rules.push_back("uniform net weights (--place-weights uniform)");
        res.error = "cannot export inferred floorplan: region inference is disabled (--place-weights uniform)";
        return res;
    }
    if (!options.floorplan.empty()) {
        std::string in_err;
        if (!validate_floorplan(options.floorplan, &in_err)) {
            res.error = "invalid input floorplan: " + in_err;
            return res;
        }
    }
    res.regions = *regions;
    for (const auto& kind : options.pin_classes) res.unrepresentable_rules.push_back("place-" + kind);

    // Kill criterion: refuse if active soft decoupling pin rules or bypass-loop reservations
    // cannot be held in floorplan schema_version = 1 without loss.
    if (options.place_decoupling) {
        const KiCadDesignRules* rules_ptr = options.design_rules ? &(*options.design_rules) : nullptr;
        const PlacerBoard pb = build_placer_board_from_placement(placement, pcb, rules_ptr, regions);
        const double escape_um = br.default_via_dia_um + 2.0 * br.default_clearance_um;
        const DecouplingPlan dplan =
            assign_decoupling_capacitors(pb, decoupling, options.floorplan, options.decoupling_loops, escape_um);
        for (const DecouplingRule& dr : dplan.rules) {
            if (dr.weight > 0.0) {
                res.unrepresentable_rules.push_back(
                    "decoupling_rule:" + dr.cap_ref + "->" + dr.ic_ref + "." + dr.pin);
            }
        }
    }
    for (const DecouplingLoopSpec& loop : options.decoupling_loops) {
        if (loop.reserve_before_routing) {
            res.unrepresentable_rules.push_back("bypass_loop:" + loop.name);
        }
    }

    // Collect valid non-empty part references on the board.
    std::set<std::string> valid_refs;
    for (const PlacementPart& part : placement.parts) {
        if (!part.reference.empty()) valid_refs.insert(part.reference);
    }

    // Kill criterion: if two footprints share one reference string and region inference placed
    // them into two distinct regions, FloorplanBlock::refs cannot represent that split without loss.
    std::map<std::string, std::string> inferred_ref_owner;
    for (const DiscoveredRegion& reg : regions->regions) {
        std::set<std::string> reg_unique;
        for (const std::string& r : reg.member_refs) {
            if (valid_refs.count(r)) reg_unique.insert(r);
        }
        for (const std::string& r : reg_unique) {
            const auto [it, inserted] = inferred_ref_owner.emplace(r, reg.name);
            if (!inserted && it->second != reg.name) {
                res.unrepresentable_rules.push_back(
                    "shared_reference:" + r + " (" + it->second + ", " + reg.name + ")");
            }
        }
    }

    if (!res.unrepresentable_rules.empty()) {
        std::ostringstream msg;
        msg << "cannot export floorplan without loss; unrepresentable rule(s): ";
        for (std::size_t i = 0; i < res.unrepresentable_rules.size(); ++i) {
            if (i > 0) msg << ", ";
            msg << res.unrepresentable_rules[i];
        }
        res.error = msg.str();
        return res;
    }

    FloorplanSpec out;
    out.schema_version = kPlacerFloorplanSchemaVersion;

    std::set<std::string> existing_block_names;
    std::set<std::string> covered_refs;
    for (FloorplanBlock blk : options.floorplan.blocks) {
        if (blk.source.empty()) blk.source = "user";
        sort_unique_strings(blk.refs);
        sort_unique_strings(blk.ref_globs);
        sort_unique_strings(blk.sheet_names);
        sort_unique_strings(blk.group_names);
        existing_block_names.insert(blk.name);
        for (const auto& r : blk.refs) covered_refs.insert(r);
        for (const PlacementPart& part : placement.parts) {
            if (!part.reference.empty() &&
                floorplan_block_selects(blk, part.reference, part.sheetname, part.group_names)) {
                covered_refs.insert(part.reference);
            }
        }
        out.blocks.push_back(std::move(blk));
    }

    std::map<std::string, std::string> region_to_block;
    for (const DiscoveredRegion& reg : regions->regions) {
        if (existing_block_names.count(reg.name)) {
            if (reg.member_refs.size() >= 2) region_to_block[reg.name] = reg.name;
            continue;
        }
        std::vector<std::string> real_refs;
        for (const std::string& r : reg.member_refs) {
            if (valid_refs.count(r) && !covered_refs.count(r)) real_refs.push_back(r);
        }
        sort_unique_strings(real_refs);
        if (real_refs.empty()) continue;

        FloorplanBlock blk;
        blk.name = unique_clear_block_name(reg.name, existing_block_names);
        blk.domain = reg.domain_label.empty() ? region_kind_name(reg.kind) : reg.domain_label;
        blk.source = floorplan_source_from_region(reg.source);
        blk.refs = std::move(real_refs);
        blk.cohesion_weight = 1.0;
        for (const RegionCohesionRule& coh : regions->placement_rules.region_cohesion) {
            if (coh.region_name == reg.name) {
                blk.cohesion_weight = std::max(0.1, coh.cohesion_weight);
                break;
            }
        }
        blk.region_weight = 1.0;
        blk.preferred_side = PlacerSidePreference::Any;
        // Item 46: never populate target_box_um or hard_fence_um from movable parts.
        existing_block_names.insert(blk.name);
        if (reg.member_refs.size() >= 2) region_to_block[reg.name] = blk.name;
        out.blocks.push_back(std::move(blk));
    }

    // Keep-away rules: preserve user rules, then append inferred rules matching merge_region_rules_into_floorplan.
    std::set<std::pair<std::string, std::string>> existing_ka;
    for (FloorplanKeepAway ka : options.floorplan.keep_away) {
        if (ka.source.empty()) ka.source = "user";
        const auto key = (ka.block_a < ka.block_b) ? std::make_pair(ka.block_a, ka.block_b)
                                                   : std::make_pair(ka.block_b, ka.block_a);
        existing_ka.insert(key);
        out.keep_away.push_back(std::move(ka));
    }
    for (const RegionKeepAwayRule& ka : regions->placement_rules.keep_away) {
        if (ka.from_floorplan || ka.min_separation_mm <= 0.0) continue;
        const auto ita = region_to_block.find(ka.region_a);
        const auto itb = region_to_block.find(ka.region_b);
        if (ita == region_to_block.end() || itb == region_to_block.end()) continue;
        if (ita->second == itb->second) continue;
        const auto key = (ita->second < itb->second) ? std::make_pair(ita->second, itb->second)
                                                     : std::make_pair(itb->second, ita->second);
        if (!existing_ka.insert(key).second) continue;
        FloorplanKeepAway fka;
        fka.block_a = key.first;
        fka.block_b = key.second;
        fka.min_distance_um = ka.min_separation_mm * 1000.0;
        fka.weight = std::max(0.5, ka.penalty_weight);
        fka.hard = false;
        fka.source = "inferred";
        out.keep_away.push_back(std::move(fka));
    }

    // Adjacency rules: preserve user rules, then append inferred rules matching merge_region_rules_into_floorplan.
    std::set<std::pair<std::string, std::string>> existing_adj;
    for (FloorplanAdjacency adj : options.floorplan.adjacency) {
        if (adj.source.empty()) adj.source = "user";
        const auto key = (adj.block_a < adj.block_b) ? std::make_pair(adj.block_a, adj.block_b)
                                                     : std::make_pair(adj.block_b, adj.block_a);
        existing_adj.insert(key);
        out.adjacency.push_back(std::move(adj));
    }
    for (const RegionAdjacencyRule& adj : regions->placement_rules.adjacency) {
        if (adj.from_floorplan || adj.weight <= 0.0) continue;
        const auto ita = region_to_block.find(adj.region_a);
        const auto itb = region_to_block.find(adj.region_b);
        if (ita == region_to_block.end() || itb == region_to_block.end()) continue;
        if (ita->second == itb->second) continue;
        const auto key = (ita->second < itb->second) ? std::make_pair(ita->second, itb->second)
                                                     : std::make_pair(itb->second, ita->second);
        if (!existing_adj.insert(key).second) continue;
        FloorplanAdjacency fadj;
        fadj.block_a = key.first;
        fadj.block_b = key.second;
        fadj.weight = adj.weight;
        fadj.max_distance_um = 0.0;
        fadj.source = "inferred";
        out.adjacency.push_back(std::move(fadj));
    }

    // Preserve user part_rules, connectors, channel_arrays, and intent without loss.
    for (FloorplanPartRule pr : options.floorplan.part_rules) {
        if (pr.source.empty()) pr.source = "user";
        out.part_rules.push_back(std::move(pr));
    }
    for (FloorplanConnector c : options.floorplan.connectors) {
        if (c.source.empty()) c.source = "user";
        out.connectors.push_back(std::move(c));
    }
    for (FloorplanChannelArray ca : options.floorplan.channel_arrays) {
        if (ca.source.empty()) ca.source = "user";
        out.channel_arrays.push_back(std::move(ca));
    }
    out.pin_rules = options.floorplan.pin_rules;
    out.intent = options.floorplan.intent;

    // Canonical sorting so input part/net/JSON order changes nothing and write->read->write is byte-identical.
    std::sort(out.blocks.begin(), out.blocks.end(),
              [](const FloorplanBlock& a, const FloorplanBlock& b) { return a.name < b.name; });
    std::sort(out.keep_away.begin(), out.keep_away.end(),
              [](const FloorplanKeepAway& a, const FloorplanKeepAway& b) {
                  return std::tie(a.block_a, a.block_b, a.min_distance_um, a.weight, a.hard, a.source) <
                         std::tie(b.block_a, b.block_b, b.min_distance_um, b.weight, b.hard, b.source);
              });
    std::sort(out.adjacency.begin(), out.adjacency.end(),
              [](const FloorplanAdjacency& a, const FloorplanAdjacency& b) {
                  return std::tie(a.block_a, a.block_b, a.weight, a.max_distance_um, a.source) <
                         std::tie(b.block_a, b.block_b, b.weight, b.max_distance_um, b.source);
              });
    std::sort(out.part_rules.begin(), out.part_rules.end(),
              [](const FloorplanPartRule& a, const FloorplanPartRule& b) {
                  const bool afp = a.fixed_point_um.has_value();
                  const bool bfp = b.fixed_point_um.has_value();
                  const double ax = afp ? a.fixed_point_um->x : 0.0;
                  const double ay = afp ? a.fixed_point_um->y : 0.0;
                  const double bx = bfp ? b.fixed_point_um->x : 0.0;
                  const double by = bfp ? b.fixed_point_um->y : 0.0;
                  return std::tie(a.ref, a.board_edge, a.attach_to_part, a.attach_to_pin, a.max_distance_mm,
                                  a.edge_margin_mm, afp, ax, ay, a.source_page, a.source) <
                         std::tie(b.ref, b.board_edge, b.attach_to_part, b.attach_to_pin, b.max_distance_mm,
                                  b.edge_margin_mm, bfp, bx, by, b.source_page, b.source);
              });
    std::sort(out.connectors.begin(), out.connectors.end(),
              [](const FloorplanConnector& a, const FloorplanConnector& b) {
                  return std::tie(a.ref, a.edge, a.angle_deg, a.source) <
                         std::tie(b.ref, b.edge, b.angle_deg, b.source);
              });
    std::sort(out.channel_arrays.begin(), out.channel_arrays.end(),
              [](const FloorplanChannelArray& a, const FloorplanChannelArray& b) { return a.name < b.name; });
    std::sort(out.intent.hot_loops.begin(), out.intent.hot_loops.end(),
              [](const HotLoopIntent& a, const HotLoopIntent& b) { return a.name < b.name; });
    std::sort(out.intent.chains.begin(), out.intent.chains.end(),
              [](const ChainIntent& a, const ChainIntent& b) { return a.name < b.name; });
    std::sort(out.intent.crystal_min_edge_mm.begin(), out.intent.crystal_min_edge_mm.end());
    std::sort(out.intent.radio_max_edge_mm.begin(), out.intent.radio_max_edge_mm.end());
    std::sort(out.intent.blocks.begin(), out.intent.blocks.end(),
              [](const BlockIntent& a, const BlockIntent& b) { return a.name < b.name; });
    std::sort(out.intent.rows.begin(), out.intent.rows.end(),
              [](const RowIntent& a, const RowIntent& b) { return a.name < b.name; });

    std::string err;
    if (!validate_floorplan(out, &err)) {
        res.error = "exported floorplan failed validation: " + err;
        return res;
    }
    std::string json = format_floorplan_json(out);
    FloorplanSpec reparsed;
    if (!parse_floorplan_json(json, reparsed, &err)) {
        res.error = "exported floorplan failed round-trip parse: " + err;
        return res;
    }

    res.ok = true;
    res.floorplan = std::move(out);
    res.json = std::move(json);
    return res;
}

}  // namespace

FloorplanExportResult export_floorplan(const KiCadPcb& pcb, const PlaceRouteLoopOptions& options) {
    const PlacementBoard placement = extract_placement_board(pcb);
    const KiCadDesignRules* rules_ptr = options.design_rules ? &(*options.design_rules) : nullptr;
    const ResolvedBoardDesignRules br = resolve_board_design_rules(
        rules_ptr, options.default_width_um, options.default_clearance_um,
        options.default_via_diameter_um, options.default_via_drill_um);
    FloorplanSpec effective_fp;
    (void)compile_placement_rule_areas(
        placement, options.floorplan, options.rule_areas_mode,
        options.placer_options.allow_side_flip, effective_fp);
    PlaceRouteLoopAssumptions assumptions;
    auto data = prepare_placement(pcb, placement, options, effective_fp, assumptions, false, true);
    return build_editable_floorplan(
        placement, pcb, options, data.regions ? &(*data.regions) : nullptr, data.decoupling, br);
}

PlacementRuleAreaReport evaluate_placement_rule_areas(
    const PlacementBoard& placement,
    const FloorplanSpec* user_floorplan,
    RuleAreasMode mode) {
    FloorplanSpec effective;
    const FloorplanSpec empty_fp;
    const auto compiled = compile_placement_rule_areas(
        placement, user_floorplan ? *user_floorplan : empty_fp,
        mode == RuleAreasMode::Off ? RuleAreasMode::Soft : mode, false, effective);
    if (!compiled) {
        PlacementRuleAreaReport empty;
        empty.mode = mode;
        return empty;
    }
    PlacementRuleAreaReport out = *compiled;
    out.mode = mode;
    return out;
}

std::string placement_rule_area_messages(const PlacementRuleAreaReport& report) {
    std::ostringstream os;
    for (const auto& note : report.notes) {
        os << "rule-areas: " << note.type << ": " << note.detail << "\n";
    }
    for (const auto& area : report.areas) {
        if (area.outside_parts.empty()) continue;
        os << "rule-areas: " << area.name << " (" << area.source_type << " '" << area.source
           << "'): outside parts:";
        for (const auto& ref : area.outside_parts) os << " " << ref;
        os << "\n";
    }
    return os.str();
}

FloorplanPreview preview_floorplan(const KiCadPcb& pcb, const PlaceRouteLoopOptions& options) {
    if (!options.enable_region_inference) throw std::invalid_argument("Preview requires region inference");
    const PlacementBoard initial_placement = extract_placement_board(pcb);
    FloorplanSpec effective_fp;
    (void)compile_placement_rule_areas(
        initial_placement, options.floorplan, options.rule_areas_mode,
        options.placer_options.allow_side_flip, effective_fp);
    PlaceRouteLoopAssumptions assumptions;
    auto data = prepare_placement(pcb, initial_placement, options, effective_fp, assumptions, true);
    data.regions->input_signals = std::move(data.signals);
    return {std::move(*data.regions), std::move(data.svg)};
}

namespace {
std::vector<DecapHinge> refine_pin_spans(PlacerBoard& board, const PlacerBoard& reference,
                                        const FloorplanSpec& floorplan, const PlacerOptions& placer,
                                        const PlaceRouteLoopOptions& options, const DecouplingFacts& facts,
                                        const ResolvedBoardDesignRules& rules, PlacementSnapshot& snapshot) {
    snapshot = closure_snapshot(board);
    const auto plan = assign_decoupling_capacitors(board, facts, options.floorplan, options.decoupling_loops,
                                                   rules.default_via_dia_um + 2 * rules.default_clearance_um);
    auto hinges = dynamic_hinges(snapshot, facts, plan, *options.decap_limits);
    refine_decaps(board, snapshot, hinges, std::llround(placer.placement_grid_um * 1000), [&] {
        return verify_placement_legality(board, floorplan, placer, &reference).ok;
    });
    return hinges;
}

// Prefer the most crowded terminal on a net that KiCad still lists as open.
// The map order gives a stable tie break. Select again after every accepted move.
std::optional<PlacementPoint> escape_pad(const PlacementSnapshot& snapshot, const ClosureScore& score,
                                          PlacementNm radius) {
    std::optional<PlacementPoint> best;
    std::size_t crowd = 0;
    for (const auto& [ref, part] : snapshot.parts) {
        for (const auto& [id, pin] : part.pins) {
            if (!score.opens_by_net.contains(pin.net)) continue;
            const auto pad = placement_world(part.pose, pin.local);
            std::size_t nearby = 0;
            for (const auto& [other, p] : snapshot.parts)
                if (!p.locked && placement_distance(p.pose.origin, pad) <= radius) ++nearby;
            if (!best || nearby > crowd) {
                best = pad;
                crowd = nearby;
            }
        }
    }
    return best;
}
}  // namespace

PlaceOnlyResult run_place_only(const KiCadPcb& pcb, const PlaceRouteLoopOptions& options) {
    PlaceOnlyResult res;
    const PlacementBoard initial_placement = extract_placement_board(pcb);
    const PlacementClassificationReport cls =
        classify_placement_parts(initial_placement, options.placement_mode);
    if (!cls.ok) {
        res.invalid_input = true;
        res.error = cls.error_message.empty() ? cls.error_code : cls.error_message;
        return res;
    }

    const KiCadDesignRules* rules_ptr = options.design_rules ? &(*options.design_rules) : nullptr;
    const ResolvedBoardDesignRules br = resolve_board_design_rules(
        rules_ptr, options.default_width_um, options.default_clearance_um,
        options.default_via_diameter_um, options.default_via_drill_um);

    FloorplanSpec effective_floorplan;
    auto rule_areas_rep = compile_placement_rule_areas(
        initial_placement, options.floorplan, options.rule_areas_mode,
        options.placer_options.allow_side_flip, effective_floorplan);

    PlaceRouteLoopAssumptions assumptions;
    auto data = prepare_placement(
        pcb, initial_placement, options, effective_floorplan, assumptions,
        options.capture_floorplan_svg && options.placement_mode != PlacementMode::Off,
        options.capture_floorplan_export);
    res.floorplan_svg = std::move(data.svg);
    if (options.capture_floorplan_export) {
        res.floorplan_export = build_editable_floorplan(
            initial_placement, pcb, options, data.regions ? &(*data.regions) : nullptr, data.decoupling, br);
        if (!res.floorplan_export->ok) {
            res.invalid_input = true;
            res.error = res.floorplan_export->error;
            return res;
        }
    }

    const PlacementIdentityTable init_ids = build_placement_identities(initial_placement);
    FloorplanSpec base_floorplan = effective_floorplan;
    if (data.regions) {
        res.region_count = static_cast<int>(data.regions->regions.size());
        res.region_other_parts = data.regions->other_parts;
        base_floorplan = merge_region_rules_into_floorplan(effective_floorplan, *data.regions, init_ids, &initial_placement);
        if (const auto& trial = options.net_weight_trial) {
            for (auto& net : data.regions->placement_rules.net_weights) {
                if (trial->mode == NetWeightTrial::Mode::Equal) {
                    net.weight = 1.0;
                } else if (net.role == trial->role) {
                    net.weight *= trial->mode == NetWeightTrial::Mode::Half ? 0.5 : 2.0;
                }
            }
        }
    }

    PlacerBoard initial_placer_board = build_placer_board_from_placement(
        initial_placement, pcb, rules_ptr, data.regions ? &(*data.regions) : nullptr);

    PlacerOptions base_placer_opt = options.placer_options;
    base_placer_opt.copper_to_edge_um = std::max({base_placer_opt.copper_to_edge_um,
        br.edge_clearance_um, options.router_options.edge_clearance_um});
    if (options.placement_mode == PlacementMode::Missing) {
        const PlacerIdentityTable placer_ids = resolve_placer_identities(initial_placer_board);
        bool any_movable = false;
        for (std::size_t pi = 0; pi < initial_placer_board.parts.size(); ++pi) {
            auto& pp = initial_placer_board.parts[pi];
            const bool cls_movable =
                pp.source_order.has_value() && *pp.source_order < cls.parts.size() &&
                cls.parts[*pp.source_order].movable;
            const bool static_unc =
                is_static_unconnected_part(initial_placer_board, placer_ids, pi, &options.floorplan);
            const bool fixed_fid =
                is_local_fiducial_part(pp) ||
                (base_placer_opt.fiducials_mode == FiducialPlacementMode::Stay && is_global_fiducial_part(pp));
            if (!cls_movable || static_unc || fixed_fid) {
                pp.locked = true;
            } else {
                any_movable = true;
            }
        }
        base_placer_opt.mode = any_movable ? PlacerMode::All : PlacerMode::Missing;
    } else {
        base_placer_opt.mode = to_placer_mode(options.placement_mode);
    }
    add_decoupling_plan(base_floorplan, options, effective_floorplan.blocks.size(),
                        initial_placer_board, data.decoupling, br, data.critical);
    add_layout_plan(base_floorplan, options, pcb, initial_placement, initial_placer_board);

    if (initial_placer_board.has_valid_outline()) {
        const Box ob = initial_placer_board.outline_bbox();
        const double min_dim = std::min(ob.x1 - ob.x0, ob.y1 - ob.y0);
        const double desired_margin =
            std::max(br.edge_clearance_um, options.router_options.edge_clearance_um) + 100.0;
        if (min_dim > desired_margin * 4.0) {
            base_placer_opt.outline_margin_um =
                std::max(base_placer_opt.outline_margin_um, desired_margin);
        }
    }

    if (options.placement_mode != PlacementMode::Off && !effective_floorplan.empty()) {
        const FloorplanFeasibilityResult feas =
            check_floorplan_feasibility(initial_placer_board, effective_floorplan, base_placer_opt);
        for (const auto& d : feas.diagnostics) {
            if (d.code == "ambiguous_ref") {
                append_unique_note(assumptions.ambiguous_rules, d.detail);
            }
        }
        if (!feas.ok) {
            res.invalid_input = true;
            std::string fatal_detail;
            for (const auto& d : feas.diagnostics) {
                if (d.fatal) {
                    fatal_detail = d.detail;
                    break;
                }
            }
            res.error = !fatal_detail.empty()
                            ? fatal_detail
                            : (feas.diagnostics.empty() ? "floorplan feasibility check failed"
                                                        : feas.diagnostics.front().detail);
            res.placer.report.rule_areas = rule_areas_rep;
            return res;
        }
    }

    std::function<void(PlacerBoard&)> refine;
    if (options.decap_limits) {
        refine = [&](PlacerBoard& board) {
            PlacementSnapshot snapshot;
            refine_pin_spans(board, initial_placer_board, base_floorplan, base_placer_opt,
                             options, data.decoupling, br, snapshot);
        };
    }
    res.placer = place_board_with_refinement(initial_placer_board, base_floorplan, base_placer_opt, refine);
    if (data.regions) {
        report_region_gaps(res.placer.report.spacing, options, *data.regions,
                           res.placer.board, res.placer.report);
    }
    res.placer.report.input_signals = std::move(data.signals);
    for (const auto& note : assumptions.identity_notes) {
        append_unique_note(res.placer.report.identity_notes, note);
    }
    for (const auto& amb : assumptions.ambiguous_rules) {
        append_unique_note(res.placer.report.ambiguous_rules, amb);
    }
    const std::vector<PlacementMove> moves =
        extract_placement_moves(initial_placement, res.placer.board);
    const PlacementWriteResult pwr = apply_placement_moves_to_pcb_text(pcb.raw_text, moves);
    if (pwr.ok) {
        std::string placed_text = pwr.pcb_text;
        if (options.place_designators && options.placement_mode != PlacementMode::Off && !moves.empty()) {
            DesignatorPlacementOptions dopt = options.designator_options;
            dopt.edge_clearance_um = std::max({dopt.edge_clearance_um, br.edge_clearance_um,
                                               options.router_options.edge_clearance_um});
            const DesignatorPlacementResult dpr = place_reference_designators(placed_text, moves, dopt);
            if (dpr.ok) {
                placed_text = dpr.pcb_text;
                res.placer.report.designators = dpr.report;
            }
        }
        res.placed_pcb_text = placed_text;
        const KiCadPcb placed_pcb = read_kicad_pcb(placed_text);
        const PlacementBoard placed_board = extract_placement_board(placed_pcb);
        const bool allow_stayed_fids = base_placer_opt.fiducials_mode == FiducialPlacementMode::Stay;
        res.kicad_legality = check_placement_legality(placed_board, rules_ptr, allow_stayed_fids);
        for (const auto& v : res.kicad_legality.violations) {
            if (!v.rule.empty()) res.placer.report.spacing.board_rule_findings.push_back(v.detail);
        }
        // Check only the rules of the user. The inferred region blocks are wishes.
        if (options.placement_mode != PlacementMode::Off && !options.floorplan.empty()) {
            res.placer.report.floorplan_rules =
                check_floorplan_rules(placed_pcb, options.floorplan, rules_ptr, base_placer_opt);
        }
        if (rule_areas_rep) refresh_rule_area_outside_parts(placed_board, *rule_areas_rep);
    } else {
        res.placed_pcb_text = pcb.raw_text;
        res.error = pwr.errors.empty() ? "failed to apply placement moves" : pwr.errors.front();
    }
    res.placer.report.rule_areas = std::move(rule_areas_rep);

    res.ok = pwr.ok && res.placer.ok && res.placer.report.legality.ok && res.kicad_legality.legal;
    if (!res.ok && res.error.empty()) {
        if (!res.placer.report.error.empty()) {
            res.error = res.placer.report.error;
        } else if (!res.placer.report.legality.violations.empty()) {
            res.error = res.placer.report.legality.violations.front().detail;
        } else if (const auto* found = res.kicad_legality.first_error()) {
            res.error = found->detail;
        }
    }
    // A legal placement that breaks a hard rule is not a good result. The board is still written.
    const auto& floorplan_rules = res.placer.report.floorplan_rules;
    if (floorplan_rules.hard_rule_broken()) {
        if (res.ok) {
            res.error = "hard floorplan rules that are not met: " +
                        std::to_string(floorplan_rules.count_hard(FloorplanRuleState::NotMet));
            res.placer.report.error = res.error;
        }
        res.ok = res.placer.report.ok = false;
    }
    return res;
}

// A grid trial uses the same board adapter, design rules, routing, thermal
// solve and write-back as the ordinary loop. Never place its parts again.
static PlaceRouteLoopResult run_loop(const KiCadPcb& pcb, const PlaceRouteLoopOptions& options,
                                     const PlacerBoard* grid_candidate) {
    PlaceRouteLoopResult res;
    res.max_rounds = options.max_rounds;
    if (options.thermal_dc_options.surface_loss) {
        constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
        auto& a = res.final_thermal_dc.assumptions;
        a.film_coeff_w_m2k = kNaN;
        a.film_coeff_top_w_m2k = kNaN;
        a.film_coeff_bot_w_m2k = kNaN;
        auto& loss = a.surface_loss.emplace();
        loss.model = *options.thermal_dc_options.surface_loss;
        loss.length_m = kNaN;
        loss.top = {kNaN, kNaN, kNaN};
        loss.bottom = {kNaN, kNaN, kNaN};
        loss.rounds = 0;
        loss.residual_c = kNaN;
        if (std::isfinite(loss.model.air_speed_m_s) && loss.model.air_speed_m_s > 0.0) {
            a.forced_air = init_forced_air_report(
                loss.model.air_speed_m_s,
                loss.model.air_angle_deg,
                loss.model.air_channel_height_m,
                loss.model.convection_mode);
        }
    }

    // 0. Validate inputs up front.
    if (options.max_rounds < 1) {
        res.verdict = LoopVerdict::InvalidInput;
        res.recommended_exit_code = 2;
        res.error = "max_rounds must be >= 1";
        return res;
    }
    if (options.threads < 0) {
        res.verdict = LoopVerdict::InvalidInput;
        res.recommended_exit_code = 2;
        res.error = "threads must be >= 0";
        return res;
    }
    if (!(options.width_escalation_factor > 1.0) || !std::isfinite(options.width_escalation_factor)) {
        res.verdict = LoopVerdict::InvalidInput;
        res.recommended_exit_code = 2;
        res.error = "width_escalation_factor must be > 1.0";
        return res;
    }

    const PlacementBoard initial_placement = extract_placement_board(pcb);
    const PlacementClassificationReport cls =
        classify_placement_parts(initial_placement, options.placement_mode);
    if (!cls.ok) {
        res.verdict = LoopVerdict::InvalidInput;
        res.recommended_exit_code = 2;
        res.error = cls.error_message.empty() ? cls.error_code : cls.error_message;
        return res;
    }

    const KiCadDesignRules* rules_ptr = options.design_rules ? &(*options.design_rules) : nullptr;
    const ResolvedBoardDesignRules br = resolve_board_design_rules(
        rules_ptr, options.default_width_um, options.default_clearance_um,
        options.default_via_diameter_um, options.default_via_drill_um);

    // 1. Resolve per-layer copper weights and initialize explicit assumptions.
    std::vector<std::string> copper_layer_names = pcb.copper_layer_names();
    if (copper_layer_names.empty()) {
        copper_layer_names = {"F.Cu", "B.Cu"};
    }
    const auto layer_coppers = resolve_loop_copper_weights(pcb.stackup, copper_layer_names);
    res.assumptions.temperatures_are_simulated = true;
    res.assumptions.disclaimer = kThermalDcDisclaimer;
    res.assumptions.simulation_note = kPlaceRouteLoopSimulationNote;
    res.assumptions.layers = layer_coppers;
    res.assumptions.copper_thickness_source = summarize_copper_thickness_source(layer_coppers);
    res.assumptions.ambient_c = options.thermal_materials.ambient_c;
    res.assumptions.film_coeff_w_m2k = options.thermal_materials.film_coeff_w_m2k;
    res.assumptions.placement_film_coeff_w_m2k = options.thermal_placement_options.film_coeff_w_m2k;
    const bool has_forced_air =
        (options.thermal_dc_options.surface_loss &&
         std::isfinite(options.thermal_dc_options.surface_loss->air_speed_m_s) &&
         options.thermal_dc_options.surface_loss->air_speed_m_s > 0.0) ||
        (std::isfinite(options.thermal_placement_options.air_speed_m_s) &&
         options.thermal_placement_options.air_speed_m_s > 0.0);
    if (has_forced_air) {
        res.assumptions.airflow = "forced_air_laminar_flat_plate";
    }
    res.assumptions.default_temp_rise_c = options.current_sizing_config.delta_t_c;
    res.assumptions.via_plating_um = options.thermal_materials.via_plating_um;

    FloorplanSpec effective_floorplan;
    auto rule_areas_rep = compile_placement_rule_areas(
        initial_placement, options.floorplan, options.rule_areas_mode,
        options.placer_options.allow_side_flip, effective_floorplan);

    auto data = prepare_placement(pcb, initial_placement, options, effective_floorplan, res.assumptions,
                                  options.capture_floorplan_svg && options.placement_mode != PlacementMode::Off,
                                  options.capture_floorplan_export);
    res.floorplan_svg = std::move(data.svg);
    res.input_signals = std::move(data.signals);
    if (options.capture_floorplan_export) {
        res.floorplan_export = build_editable_floorplan(
            initial_placement, pcb, options, data.regions ? &(*data.regions) : nullptr, data.decoupling, br);
        if (!res.floorplan_export->ok) {
            res.verdict = LoopVerdict::InvalidInput;
            res.recommended_exit_code = 2;
            res.error = res.floorplan_export->error;
            return res;
        }
    }
    const auto& infer_report = data.currents;
    const auto& effective_currents = data.net_specs;
    const auto& base_part_specs = data.part_specs;
    const auto& region_report = data.regions;
    const PlacementIdentityTable init_ids = build_placement_identities(initial_placement);
    FloorplanSpec base_floorplan = effective_floorplan;
    if (region_report) {
        res.region_count = static_cast<int>(region_report->regions.size());
        res.region_other_parts = region_report->other_parts;
        base_floorplan = merge_region_rules_into_floorplan(effective_floorplan, *region_report, init_ids, &initial_placement);
    }

    // Validate caller floorplan feasibility up front when placement is active.
    PlacerBoard initial_placer_board = build_placer_board_from_placement(
        initial_placement, pcb, rules_ptr, region_report ? &(*region_report) : nullptr);

    PlacerOptions base_placer_opt = options.placer_options;
    base_placer_opt.copper_to_edge_um = std::max({base_placer_opt.copper_to_edge_um,
        br.edge_clearance_um, options.router_options.edge_clearance_um});
    // Under PlacementMode::Missing, lock all non-movable (already on-board or locked) parts
    // and run the placer with PlacerMode::All so the exact initial movable set remains active
    // across global placement, legalization, refinement, and multi-round thermal re-placement.
    if (options.placement_mode == PlacementMode::Missing) {
        const PlacerIdentityTable placer_ids = resolve_placer_identities(initial_placer_board);
        bool any_movable = false;
        for (std::size_t pi = 0; pi < initial_placer_board.parts.size(); ++pi) {
            auto& pp = initial_placer_board.parts[pi];
            const bool cls_movable =
                pp.source_order.has_value() && *pp.source_order < cls.parts.size() &&
                cls.parts[*pp.source_order].movable;
            const bool static_unc =
                is_static_unconnected_part(initial_placer_board, placer_ids, pi, &options.floorplan);
            const bool fixed_fid =
                is_local_fiducial_part(pp) ||
                (base_placer_opt.fiducials_mode == FiducialPlacementMode::Stay && is_global_fiducial_part(pp));
            if (!cls_movable || static_unc || fixed_fid) {
                pp.locked = true;
            } else {
                any_movable = true;
            }
        }
        base_placer_opt.mode = any_movable ? PlacerMode::All : PlacerMode::Missing;
    } else {
        base_placer_opt.mode = to_placer_mode(options.placement_mode);
    }
    add_decoupling_plan(base_floorplan, options, effective_floorplan.blocks.size(),
                        initial_placer_board, data.decoupling, br, data.critical);
    add_layout_plan(base_floorplan, options, pcb, initial_placement, initial_placer_board);
    // Keep placed pads safely inside the router's & KiCad's copper-to-edge clearance when the
    // board outline has room for it.
    if (initial_placer_board.has_valid_outline()) {
        const Box ob = initial_placer_board.outline_bbox();
        const double min_dim = std::min(ob.x1 - ob.x0, ob.y1 - ob.y0);
        const double desired_margin =
            std::max(br.edge_clearance_um, options.router_options.edge_clearance_um) + 100.0;
        if (min_dim > desired_margin * 4.0) {
            base_placer_opt.outline_margin_um =
                std::max(base_placer_opt.outline_margin_um, desired_margin);
        }
    }

    if (options.placement_mode != PlacementMode::Off && !effective_floorplan.empty()) {
        const FloorplanFeasibilityResult feas =
            check_floorplan_feasibility(initial_placer_board, effective_floorplan, base_placer_opt);
        for (const auto& d : feas.diagnostics) {
            if (d.code == "ambiguous_ref") {
                append_unique_note(res.assumptions.ambiguous_rules, d.detail);
            }
        }
        if (!feas.ok) {
            res.verdict = LoopVerdict::InvalidInput;
            res.recommended_exit_code = 2;
            std::string fatal_detail;
            for (const auto& d : feas.diagnostics) {
                if (d.fatal) {
                    fatal_detail = d.detail;
                    break;
                }
            }
            res.error = !fatal_detail.empty()
                            ? fatal_detail
                            : (feas.diagnostics.empty() ? "floorplan feasibility check failed"
                                                        : feas.diagnostics.front().detail);
            res.rule_areas = rule_areas_rep;
            for (const auto& d : feas.diagnostics) {
                res.unmet_requirements.push_back(
                    {unmet_requirement_kind_name(UnmetRequirementKind::Floorplan), d.block_name,
                     d.detail, 0.0, 0.0, 0.0, "count"});
            }
            return res;
        }
    }

    if (options.gpu_placer && !grid_candidate) {
        if (options.placement_mode == PlacementMode::Off || options.max_rounds != 1 ||
            options.layout_templates || options.router_options.time_limit_s > 0) {
            res.verdict = LoopVerdict::InvalidInput;
            res.recommended_exit_code = 2;
            res.error = "Grid placement needs one placement round without layout templates or a time limit.";
            return res;
        }
        // The route verifier cannot check thermal spokes after a pour refill.
        const auto copper_pour = [&](const KiCadZone& zone) {
            return !zone.is_keepout && std::any_of(copper_layer_names.begin(), copper_layer_names.end(),
                [&](const std::string& layer) { return zone.on_layer(layer); });
        };
        const auto& routing = options.router_options;
        if (options.enable_auto_planes || routing.power_stage_pours || !routing.plane_specs.empty() ||
            !routing.zone_families.empty() || std::any_of(pcb.zones.begin(), pcb.zones.end(), copper_pour)) {
            res.verdict = LoopVerdict::InvalidInput;
            res.recommended_exit_code = 2;
            res.error = "Grid placement cannot verify copper pours. Use a board without pours or automatic planes.";
            return res;
        }
        GpuPlacerOptions grid;
        grid.placement = base_placer_opt;
        PlaceRouteLoopResult trial;
        grid.keep_route = [&] { res = std::move(trial); };
        auto selected = place_board_gpu(initial_placer_board, base_floorplan, grid,
            [&](const PlacerBoard& candidate, std::uint64_t) {
                trial = run_loop(pcb, options, &candidate);
                if (!trial.error.empty() || trial.rounds.empty() || trial.final_route_result.stopped_early ||
                    trial.floorplan_rules.hard_rule_broken()) return PlacerRouteScore{};
                const auto& r = trial.rounds.back();
                return PlacerRouteScore{r.placement_legal, r.verifier_violations, r.connections_routed,
                                        r.connections, r.vias, r.total_length_mm * 1000.0, 0.0};
            });
        if (!selected.board) {
            res.verdict = LoopVerdict::InvalidInput;
            res.recommended_exit_code = 2;
            res.error = selected.error;
        }
        res.gpu_placement = std::move(selected);
        return res;
    }

    PlacementSnapshot snapshot;
    std::vector<DecapHinge> hinges;
    // 4. Loop state carried across rounds.
    std::map<std::string, double> escalated_net_widths_um;
    std::map<std::string, int> escalated_net_required_vias;
    std::vector<ThermalPartSpec> working_part_specs = base_part_specs;
    ThermalPlacementOptions working_thermal_opt = options.thermal_placement_options;
    working_thermal_opt.ambient_temp_c = options.thermal_materials.ambient_c;
    working_thermal_opt.threads = std::max(1, options.threads);
    if (working_thermal_opt.max_dielectric_sublayers < 0) {
        working_thermal_opt.max_dielectric_sublayers = options.thermal_dc_options.max_dielectric_sublayers;
        working_thermal_opt.dielectric_sublayer_threshold_um = options.thermal_dc_options.dielectric_sublayer_threshold_um;
    }
    if (working_thermal_opt.air_speed_m_s == 0.0 &&
        options.thermal_dc_options.surface_loss &&
        std::isfinite(options.thermal_dc_options.surface_loss->air_speed_m_s) &&
        options.thermal_dc_options.surface_loss->air_speed_m_s > 0.0) {
        working_thermal_opt.air_speed_m_s = options.thermal_dc_options.surface_loss->air_speed_m_s;
        working_thermal_opt.air_angle_deg = options.thermal_dc_options.surface_loss->air_angle_deg;
        working_thermal_opt.air_channel_height_m =
            options.thermal_dc_options.surface_loss->air_channel_height_m;
    }

    ThermalPlacementCopperModel working_copper_model;
    working_copper_model.stackup = ThermalDcStackup::from_kicad_stackup(pcb.stackup, copper_layer_names);
    working_copper_model.layer_copper_fill_fraction.assign(copper_layer_names.size(), 0.5);

    FloorplanSpec working_floorplan = base_floorplan;
    std::map<std::pair<std::string, std::string>, double> thermal_repulsion_um;

    // Track current placement state across rounds (preserved on surgical WidenAndReroute).
    KiCadPcb current_pcb = pcb;
    PlacementBoard current_placement = initial_placement;
    PlacerBoard current_placer_board = initial_placer_board;
    std::vector<PlacementMove> current_moves;
    std::map<std::string, double> predicted_rise_by_key;
    bool need_place = (options.placement_mode != PlacementMode::Off);
    const PlacementLegalityReport initial_legality = check_placement_legality(initial_placement, rules_ptr);
    bool placement_legal = initial_legality.legal;
    int placement_violations = initial_legality.error_count();

    // 5. Bounded closed loop: Place -> Route -> Solve -> Verify -> Targeted Correction.
    for (int round = 1; round <= options.max_rounds; ++round) {
        LoopRoundRecord rec;
        rec.round = round;
        res.rounds_run = round;

        // --- Stage (a): Place ---
        if (need_place && options.placement_mode != PlacementMode::Off) {
            rec.placement_ran = true;
            // Augment floorplan with any accumulated soft hotspot-repulsion pairs.
            FloorplanSpec round_fp = working_floorplan;
            std::set<std::string> existing_bnames;
            for (const auto& b : round_fp.blocks) existing_bnames.insert(b.name);
            auto ensure_part_block = [&](const std::string& part_key) -> std::string {
                const std::string bn = "__kr_th_" + part_key;
                if (!existing_bnames.count(bn)) {
                    FloorplanBlock blk;
                    blk.name = bn;
                    blk.domain = "thermal";
                    blk.refs.push_back(part_key);
                    blk.cohesion_weight = 0.0;
                    round_fp.blocks.push_back(std::move(blk));
                    existing_bnames.insert(bn);
                }
                return bn;
            };
            for (const auto& [pair_refs, min_dist] : thermal_repulsion_um) {
                FloorplanKeepAway ka;
                ka.block_a = ensure_part_block(pair_refs.first);
                ka.block_b = ensure_part_block(pair_refs.second);
                ka.min_distance_um = min_dist;
                ka.weight = std::max(4.0, working_thermal_opt.thermal_weight * 4.0);
                ka.hard = false;
                round_fp.keep_away.push_back(std::move(ka));
            }

            // Always seed from initial_placer_board so Missing mode always re-places the exact
            // same initially off-board parts while keeping initially on-board parts fixed.
            PlacerOptions round_placer_opt = base_placer_opt;
            round_placer_opt.seed = base_placer_opt.seed + static_cast<std::uint64_t>(round - 1);

            ThermalPlacementResult tpr;
            if (grid_candidate) {
                tpr.board = *grid_candidate;
                tpr.report.legality = verify_placement_legality(
                    tpr.board, round_fp, round_placer_opt, &initial_placer_board);
                tpr.ok = tpr.report.legality.ok;
                auto& spacing = tpr.report.placer_report.spacing;
                spacing.gap_um = round_placer_opt.courtyard_margin_um;
                spacing.gap_source = round_placer_opt.courtyard_margin_source;
                spacing.grid_um = round_placer_opt.placement_grid_um;
                spacing.grid_source = round_placer_opt.placement_grid_source;
                if (tpr.board.rules) spacing.board_rules = tpr.board.rules->rules();
            } else {
                tpr = place_board_with_thermals(initial_placer_board, working_part_specs, round_fp,
                                                round_placer_opt, working_copper_model, working_thermal_opt);
            }

            if (!grid_candidate && tpr.ok && options.decap_limits) {
                hinges = refine_pin_spans(tpr.board, initial_placer_board, round_fp, round_placer_opt,
                                          options, data.decoupling, br, snapshot);
            }
            current_placer_board = tpr.board;
            rec.connectors = tpr.report.placer_report.connectors;
            res.placement_spacing = tpr.report.placer_report.spacing;
            if (region_report) {
                report_region_gaps(*res.placement_spacing, options, *region_report,
                                   current_placer_board, tpr.report.placer_report);
            }
            rec.decoupling = tpr.report.placer_report.decoupling;
            rec.layout = tpr.report.placer_report.layout;
            // The thermal step can refuse the board before the placer has it.
            if (round_fp.layout.enabled && !rec.layout) {
                rec.layout = LayoutPlacementReport{false, tpr.report.error, round_fp.layout.matches, {}};
            }
            current_moves = extract_placement_moves(initial_placement, current_placer_board);

            // Apply moves losslessly to KiCadPcb and re-extract PlacementBoard so pad shapes
            // and courtyards match KiCad 100% verbatim.
            const PlacementWriteResult pwr =
                apply_placement_moves_to_pcb_text(pcb.raw_text, current_moves);
            if (pwr.ok) {
                current_pcb = read_kicad_pcb(pwr.pcb_text);
                current_placement = extract_placement_board(current_pcb);
            } else {
                const std::string perr =
                    pwr.errors.empty() ? "failed to apply placement moves" : pwr.errors.front();
                rec.unmet.push_back({unmet_requirement_kind_name(UnmetRequirementKind::PlacementLegality),
                                     "board", perr, 1.0, 0.0, 1.0, "count"});
            }

            const bool allow_stayed_fids = base_placer_opt.fiducials_mode == FiducialPlacementMode::Stay;
            const PlacementLegalityReport kleg =
                check_placement_legality(current_placement, rules_ptr, allow_stayed_fids);
            placement_legal = pwr.ok && tpr.ok && tpr.report.legality.ok && kleg.legal;
            placement_violations = static_cast<int>(tpr.report.legality.violations.size()) +
                                   kleg.error_count() + (pwr.ok ? 0 : 1);
            for (const auto& pv : tpr.report.legality.violations) {
                rec.unmet.push_back({unmet_requirement_kind_name(UnmetRequirementKind::PlacementLegality),
                                     pv.part_a.empty() ? "board" : pv.part_a,
                                     "placer: " + pv.detail, 1.0, 0.0, 1.0, "count"});
            }
            for (const auto& kv : kleg.violations) {
                if (!kv.rule.empty()) res.placement_spacing->board_rule_findings.push_back(kv.detail);
                if (kv.severity == "warning") continue;
                rec.unmet.push_back({unmet_requirement_kind_name(UnmetRequirementKind::PlacementLegality),
                                     kv.part_ref.empty() ? "board" : kv.part_ref,
                                     "kicad: " + kv.detail, 1.0, 0.0, 1.0, "count"});
            }

            predicted_rise_by_key.clear();
            for (const auto& pe : tpr.report.parts) {
                const std::string& pk = !pe.uuid.empty() ? pe.uuid : pe.ref;
                predicted_rise_by_key[pk] = pe.predicted_rise_c;
            }
        } else {
            const bool allow_stayed_fids = base_placer_opt.fiducials_mode == FiducialPlacementMode::Stay;
            const PlacementLegalityReport kleg =
                check_placement_legality(current_placement, rules_ptr, allow_stayed_fids);
            placement_legal = kleg.legal;
            placement_violations = kleg.error_count();
        }

        // A write-back can change a pose at the file precision. Reject that
        // start before routing if the native placement fails its checks.
        if (grid_candidate && (!placement_legal ||
            (rules_ptr && !check_placement_legality(current_placement).legal))) return res;
        rec.placement_legal = placement_legal;
        rec.placement_violations = placement_violations;
        rec.hpwl_mm = compute_weighted_hpwl(current_placer_board) / 1000.0;

        // --- Stage (b): Build Router Board, apply current/copper-weight widths, & Route ---
        const bool layout_clearances = !base_floorplan.layout.targets.empty() && rec.layout && rec.layout->stopped.empty();
        Board router_board = build_native_board(
            current_pcb, current_placement, rules_ptr,
            options.default_width_um, options.default_clearance_um,
            options.default_via_diameter_um, options.default_via_drill_um, PadGeometry::PlacementLoop, layout_clearances);

        for (std::size_t ni = 0; ni < router_board.nets.size(); ++ni) {
            Net& bn = router_board.nets[ni];
            double target_w = bn.width;

            if (options.initial_current_sizing || round > 1) {
                bool prefer_plane = false;
                const double cur_w = compute_initial_net_width_floor_um(
                    router_board, static_cast<int>(ni), layer_coppers, effective_currents,
                    options.current_sizing_config, options.current_sizing_config.delta_t_c,
                    options.max_trace_width_um, prefer_plane);
                if (cur_w > target_w) target_w = cur_w;
            }
            if (const auto eit = escalated_net_widths_um.find(bn.name);
                eit != escalated_net_widths_um.end() && eit->second > target_w) {
                target_w = std::min(eit->second, options.max_trace_width_um);
            }

            if (target_w > bn.width) {
                const WidthFloorResult wf = apply_width_floors_and_ses_ceil(
                    bn.width, bn.min_width, target_w, router_board.units_per_um());
                const double applied_w = wf.resolved ? std::min(wf.encoded_um, options.max_trace_width_um)
                                                     : target_w;
                bn.width = applied_w;
                // Keep min_width at applied_w when pads can accommodate it, otherwise allow
                // pad neck-down down to the pad's narrowest copper span.
                const double min_pad = compute_net_min_pad_span_um(router_board, static_cast<int>(ni));
                if (min_pad <= 0.0 || applied_w <= min_pad + 1e-6) {
                    bn.min_width = std::max(bn.min_width, applied_w);
                } else {
                    bn.min_width = std::max(bn.min_width, std::min(applied_w, min_pad));
                }
            }
        }

        RouterOptions route_opt = options.router_options;
        // Rule areas and pad positions must follow this round's placement, including held-route trials.
        std::optional<DruRuleEngine> engine;
        if (rules_ptr && (!options.raw_dru_text.empty() || !rules_ptr->custom_rules.empty())) {
            DruEngineConfig cfg;
            cfg.raw_dru_text = options.raw_dru_text;
            engine.emplace(DruRuleEngine::compile(current_pcb, *rules_ptr, cfg));
            if (!engine->ok()) {
                res.verdict = LoopVerdict::InvalidInput;
                res.recommended_exit_code = 2;
                res.error = engine->errors().front();
                return res;
            }
            route_opt.dru_engine = &*engine;
        }
        route_opt.verify = true;
        route_opt.threads = options.threads;
        route_opt.edge_clearance_um = std::max(route_opt.edge_clearance_um, br.edge_clearance_um);
        route_opt.hole_clearance_um = std::max(route_opt.hole_clearance_um, br.hole_clearance_um);
        route_opt.hole_to_hole_um = std::max(route_opt.hole_to_hole_um, br.hole_to_hole_um);
        route_opt.stackup = current_pcb.stackup;
        route_opt.layer_copper_thickness_um.clear();
        for (const auto& lc : layer_coppers) {
            route_opt.layer_copper_thickness_um.push_back({lc.layer_name, lc.thickness_um});
        }
        route_opt.temp_rise_c = options.current_sizing_config.delta_t_c;
        route_opt.auto_planes = options.enable_auto_planes;
        if (options.initial_current_sizing || round > 1) {
            route_opt.net_currents = effective_currents;
        } else {
            route_opt.net_currents.clear();
        }

        auto stitch = [&](RouteResult& routed) {
            if (!options.enable_parallel_via_escalation || escalated_net_required_vias.empty())
                return ParallelViaEscalationResult{};
            return escalate_parallel_transition_vias(
                router_board, route_opt, escalated_net_required_vias, routed,
                options.max_parallel_vias_per_transition);
        };
        RouteResult route_res = route_board(router_board, route_opt);
        ParallelViaEscalationResult pvr = stitch(route_res);
        if (placement_legal && wants_bypass_reserve(options.decoupling_loops)) {
            RouterOptions trial_opt = route_opt;
            trial_opt.live = false;
            trial_opt.live_view = nullptr;
            // Without other fixed copper, the router must join the held copper to the other pads.
            if (router_board.fixed_wires.empty() && router_board.fixed_vias.empty()) trial_opt.incremental = -1;
            ParallelViaEscalationResult trial_pvr;
            BypassHooks hooks;
            hooks.route = [&](const BypassCopper& held, RouteResult& out) {
                out = route_board(detail::board_with_held(router_board, held), trial_opt);
                auto error = detail::adopt_held(router_board, held, out);
                if (error.empty()) trial_pvr = stitch(out);
                return error;
            };
            hooks.keep = [&] { pvr = trial_pvr; };
            rec.bypass_trials =
                run_bypass_trials(router_board, route_opt, options.decoupling_loops, route_res, hooks);
        }
        res.layout_zones.clear();
        // A finding of the placement does not matter here: each trial must be as good as the control.
        if (!base_floorplan.layout.matches.empty() && !(rec.layout && !rec.layout->stopped.empty())) {
            RouterOptions trial_opt = route_opt;
            trial_opt.live = false;
            trial_opt.live_view = nullptr;
            if (router_board.fixed_wires.empty() && router_board.fixed_vias.empty()) trial_opt.incremental = -1;
            ParallelViaEscalationResult trial_pvr;
            LayoutCopperHooks hooks;
            hooks.route = [&](const Board& trial_board, const BypassCopper& held, RouteResult& out) {
                out = route_board(detail::board_with_held(trial_board, held), trial_opt);
                auto error = detail::adopt_held(trial_board, held, out);
                if (error.empty()) trial_pvr = stitch(out);
                return error;
            };
            hooks.keep = [&] { pvr = trial_pvr; };
            rec.layout_copper = run_layout_copper(router_board, route_opt, base_floorplan.layout, current_placer_board,
                                                  zone_pours(current_pcb, router_board), route_res, hooks, res.layout_zones);
        }
        rec.parallel_vias_added = pvr.vias_added;
        rec.via_stitched_nets = pvr.stitched_nets;
        const std::vector<Violation> ver_violations = verify_routes(router_board, route_res, route_opt);

        rec.connections = route_res.connections;
        rec.connections_routed = route_res.connections_routed;
        rec.connections_off_board = route_res.connections_off_board;
        rec.verifier_violations = static_cast<int>(ver_violations.size());
        rec.vias = compute_total_route_vias(route_res);
        rec.total_length_mm = compute_total_route_length_mm(route_res);
        rec.expansions = route_res.expansions;

        // --- Stage (c): Solve on real routed copper (Item 45) & check copper/thermals ---
        ThermalDcBoard tdc_board = build_thermal_dc_board_from_routed(
            router_board, route_res, current_pcb.stackup, current_placement,
            base_part_specs, effective_currents, options.thermal_materials,
            infer_report ? &(*infer_report) : nullptr);

        ThermalDcOptions dc_opt = options.thermal_dc_options;
        dc_opt.ipc2152_delta_t_c = options.current_sizing_config.delta_t_c;
        const ThermalDcReport tdc_report = solve_coupled_thermal_dc(tdc_board, dc_opt);

        rec.total_joule_w = tdc_report.q_joule_w;
        rec.total_part_power_w = tdc_report.q_parts_w;
        rec.max_copper_temp_c = tdc_report.ok ? tdc_report.max_temp_c : options.thermal_materials.ambient_c;

        if (!tdc_report.ok) {
            rec.unmet.push_back({
                unmet_requirement_kind_name(UnmetRequirementKind::ThermalDcSolver), "board",
                tdc_report.error.empty() ? "coupled thermal-DC solver failed" : tdc_report.error,
                1.0, 0.0, 1.0, "count",
            });
        }

        // Check every connection/net's actual routed copper against its design current.
        rec.copper_checks = check_routed_copper_currents(
            router_board, route_res, current_pcb.stackup, tdc_board, tdc_report,
            effective_currents, options.net_constraints, options.current_sizing_config, dc_opt);

        // Compare real-copper part temperatures vs placement predictions and derating limits.
        std::map<std::string, const PartThermalSummary*> solved_part_map;
        for (const auto& ps : tdc_report.parts) {
            const std::string& pk = !ps.uuid.empty() ? ps.uuid : ps.ref;
            solved_part_map[pk] = &ps;
        }

        std::vector<const ThermalPartSpec*> sorted_base_specs;
        for (const auto& sp : base_part_specs) sorted_base_specs.push_back(&sp);
        std::sort(sorted_base_specs.begin(), sorted_base_specs.end(),
                  [](const ThermalPartSpec* a, const ThermalPartSpec* b) {
                      if (a->ref != b->ref) return a->ref < b->ref;
                      return a->uuid < b->uuid;
                  });

        bool any_part_thermal_fail = !tdc_report.ok;
        std::vector<std::string> failing_part_keys;
        std::map<std::string, double> failing_part_overshoot_c;
        std::map<std::string, double> failing_part_residual_c;

        for (const ThermalPartSpec* sp : sorted_base_specs) {
            const std::string& pk = !sp->uuid.empty() ? sp->uuid : sp->ref;
            PlaceRouteLoopPartThermalCheck ptc;
            ptc.ref = sp->ref;
            ptc.uuid = sp->uuid;
            ptc.power_w = sp->power_w;
            ptc.temp_limit_c = sp->temp_limit_c;
            ptc.simulated = true;

            const double amb = sp->ambient_temp_c.value_or(options.thermal_materials.ambient_c);
            const auto pit = predicted_rise_by_key.find(pk);
            ptc.predicted_rise_c = (pit != predicted_rise_by_key.end()) ? pit->second : 0.0;
            ptc.predicted_temp_c = amb + ptc.predicted_rise_c;

            if (tdc_report.ok) {
                if (const auto sit = solved_part_map.find(pk); sit != solved_part_map.end()) {
                    ptc.package = sit->second->package;
                    ptc.solved_temp_c = sit->second->max_temp_c;
                    ptc.solved_rise_c = sit->second->max_rise_c;
                } else {
                    ptc.solved_temp_c = amb;
                    ptc.solved_rise_c = 0.0;
                }
            } else {
                ptc.solved_temp_c = std::numeric_limits<double>::quiet_NaN();
                ptc.solved_rise_c = std::numeric_limits<double>::quiet_NaN();
                if (sp->temp_limit_c.has_value()) {
                    ptc.passed = false;
                    failing_part_keys.push_back(pk);
                }
            }
            // Compare a junction prediction with the junction. The existing
            // board checks keep their separate footprint temperature.
            const double rise = ptc.package && ptc.package->junction_rise_c
                ? *ptc.package->junction_rise_c : ptc.solved_rise_c;
            ptc.residual_c = std::isfinite(rise) ? (rise - ptc.predicted_rise_c) : 0.0;

            if (ptc.predicted_rise_c > rec.max_predicted_rise_c) {
                rec.max_predicted_rise_c = ptc.predicted_rise_c;
            }
            if (std::isfinite(ptc.solved_rise_c) && ptc.solved_rise_c > rec.max_solved_rise_c) {
                rec.max_solved_rise_c = ptc.solved_rise_c;
            }
            if (std::abs(ptc.residual_c) > rec.max_predicted_vs_solved_residual_c) {
                rec.max_predicted_vs_solved_residual_c = std::abs(ptc.residual_c);
            }

            if (tdc_report.ok && sp->temp_limit_c.has_value()) {
                ptc.overshoot_c = std::max(0.0, ptc.solved_temp_c - *sp->temp_limit_c);
                if (ptc.solved_temp_c > *sp->temp_limit_c + 1e-4) {
                    ptc.passed = false;
                    any_part_thermal_fail = true;
                    failing_part_keys.push_back(pk);
                    failing_part_overshoot_c[pk] = ptc.overshoot_c;
                    failing_part_residual_c[pk] = ptc.residual_c;
                }
            }
            rec.part_thermals.push_back(std::move(ptc));
        }

        // --- Stage (d): Collect all unmet requirements for this round ---
        if (!rec.placement_legal) {
            bool already_recorded = false;
            for (const auto& u : rec.unmet) {
                if (u.kind == unmet_requirement_kind_name(UnmetRequirementKind::PlacementLegality)) {
                    already_recorded = true;
                    break;
                }
            }
            if (!already_recorded) {
                rec.unmet.push_back({
                    unmet_requirement_kind_name(UnmetRequirementKind::PlacementLegality), "board",
                    "placement has " + std::to_string(rec.placement_violations) + " hard constraint violation(s)",
                    static_cast<double>(rec.placement_violations), 0.0,
                    static_cast<double>(rec.placement_violations), "count",
                });
            }
        }
        if (rec.verifier_violations > 0) {
            rec.unmet.push_back({
                unmet_requirement_kind_name(UnmetRequirementKind::DrcViolation), "board",
                "exact clearance verifier reported " + std::to_string(rec.verifier_violations) + " violation(s)",
                static_cast<double>(rec.verifier_violations), 0.0,
                static_cast<double>(rec.verifier_violations), "count",
            });
        }
        if (rec.connections_routed < rec.connections) {
            const int open_cnt = rec.connections - rec.connections_routed;
            rec.unmet.push_back({
                unmet_requirement_kind_name(UnmetRequirementKind::UnroutedConnection), "board",
                std::to_string(open_cnt) + " of " + std::to_string(rec.connections) + " connection(s) unrouted",
                static_cast<double>(open_cnt), 0.0, static_cast<double>(open_cnt), "count",
            });
        }
        rec.unmet.insert(rec.unmet.end(), rec.copper_checks.unmet.begin(), rec.copper_checks.unmet.end());
        for (const auto& pt : rec.part_thermals) {
            if (!pt.passed && pt.temp_limit_c.has_value()) {
                const std::string detail =
                    std::isfinite(pt.solved_temp_c)
                        ? ("real-copper simulated temperature " + fmt_num(pt.solved_temp_c, 2) +
                           " C exceeds derating limit " + fmt_num(*pt.temp_limit_c, 2) + " C by " +
                           fmt_num(pt.overshoot_c, 2) + " C")
                        : ("real-copper thermal solve failed before verifying derating limit " +
                           fmt_num(*pt.temp_limit_c, 2) + " C");
                rec.unmet.push_back({
                    unmet_requirement_kind_name(UnmetRequirementKind::PartThermal), pt.ref, detail,
                    std::isfinite(pt.solved_temp_c) ? pt.solved_temp_c : 0.0,
                    *pt.temp_limit_c, pt.overshoot_c, "C",
                });
            }
        }

        // Save latest snapshots as current best/final outputs.
        res.final_placement = current_placement;
        res.final_router_board = std::move(router_board);
        res.final_route_result = std::move(route_res);
        res.final_thermal_dc = std::move(tdc_report);

        // Check convergence!
        if (rec.unmet.empty()) {
            rec.correction_action = CorrectionAction::None;
            rec.correction_reason = "all placement, routing, real-copper current, and part thermal checks passed";
            res.verdict = LoopVerdict::Converged;
            res.recommended_exit_code = 0;
            res.unmet_requirements.clear();
            res.rounds.push_back(std::move(rec));
            break;
        }

        // Not converged — decide targeted correction if rounds remain.
        const bool copper_failed = !rec.copper_checks.all_passed;
        const bool can_replace = (options.placement_mode != PlacementMode::Off);
        const bool need_replace_thermal = any_part_thermal_fail || !rec.placement_legal;

        if (round < options.max_rounds) {
            bool did_widen = false;
            bool did_stitch_vias = false;
            bool did_replace = false;

            // Policy step 1: Widen-and-reroute and/or parallel via-stitching FIRST for failing copper-current nets.
            if (copper_failed) {
                for (const auto& ce : rec.copper_checks.entries) {
                    if (ce.passed) continue;
                    const bool is_via_kind =
                        (ce.bottleneck_kind == "via" || ce.bottleneck_kind == "via_barrel");
                    const bool via_bottleneck =
                        (ce.via_count > 0 && ce.required_via_count > ce.via_count) ||
                        (is_via_kind && ce.bottleneck_ampacity_a > 0.0 &&
                         ce.bottleneck_ampacity_a + 1e-6 < ce.design_current_a);
                    const bool trace_or_thermal_fail =
                        (ce.min_routed_width_um > 0.0 && ce.min_segment_ampacity_a + 1e-6 < ce.design_current_a) ||
                        (!is_via_kind && ce.bottleneck_ampacity_a > 0.0 &&
                         ce.bottleneck_ampacity_a + 1e-6 < ce.design_current_a) ||
                        (ce.copper_temp_rise_c > ce.allowed_temp_rise_c + 1e-4) ||
                        (ce.max_ir_drop_v && ce.voltage_drop_v > *ce.max_ir_drop_v + 1e-9);

                    if (options.enable_parallel_via_escalation && via_bottleneck) {
                        const int prev_req = escalated_net_required_vias[ce.net];
                        const int next_req = std::min(
                            options.max_parallel_vias_per_transition,
                            std::max({ce.required_via_count, ce.via_count + 1, prev_req + 1}));
                        if (next_req > prev_req) {
                            escalated_net_required_vias[ce.net] = next_req;
                            if (std::find(rec.via_stitched_nets.begin(), rec.via_stitched_nets.end(), ce.net) ==
                                rec.via_stitched_nets.end()) {
                                rec.via_stitched_nets.push_back(ce.net);
                            }
                            did_stitch_vias = true;
                        }
                    }

                    if (trace_or_thermal_fail || !via_bottleneck) {
                        const double cur_w =
                            std::max({ce.target_width_um, ce.min_routed_width_um, options.default_width_um});
                        const double escalated = std::min(
                            options.max_trace_width_um,
                            std::max(cur_w * options.width_escalation_factor, ce.recommended_width_um));
                        const double prev = escalated_net_widths_um[ce.net];
                        if (escalated > prev + 1.0) {
                            escalated_net_widths_um[ce.net] = escalated;
                            rec.widened_nets.push_back(ce.net);
                            did_widen = true;
                        }
                    }
                }
            }

            // Policy step 2: Thermal re-placement SECOND when any part exceeds its derating limit
            // (or placement was illegal) and placement is enabled.
            if (need_replace_thermal && can_replace) {
                did_replace = true;
                working_copper_model = build_placement_copper_model_from_routed(tdc_board, current_placement);
                working_thermal_opt.thermal_weight =
                    (working_thermal_opt.thermal_weight <= 0.0)
                        ? 2.0
                        : std::min(100.0, working_thermal_opt.thermal_weight * 2.5);
                working_thermal_opt.limit_violation_weight =
                    std::min(100.0, std::max(2.5, working_thermal_opt.limit_violation_weight * 2.5));
                working_thermal_opt.spreading_weight =
                    std::min(50.0, std::max(1.0, working_thermal_opt.spreading_weight * 1.8));

                // Strengthen per-part effective margin by real-copper overshoot/residual.
                const PlacerIdentityTable cur_ids = resolve_placer_identities(current_placer_board);
                std::map<std::string, Vec2> part_pos_yup;
                std::map<std::string, std::string> key_to_display;
                for (std::size_t pi = 0; pi < current_placer_board.parts.size(); ++pi) {
                    part_pos_yup[cur_ids.parts[pi].key] = current_placer_board.parts[pi].pos_um;
                    key_to_display[cur_ids.parts[pi].key] = cur_ids.parts[pi].display;
                }
                const Box ob = initial_placer_board.outline_bbox();
                const double board_span =
                    ob.empty() ? 20000.0 : std::hypot(ob.x1 - ob.x0, ob.y1 - ob.y0);

                std::vector<std::string> heat_source_keys;
                for (const auto& sp : base_part_specs) {
                    if (sp.power_w > 0.0) heat_source_keys.push_back(!sp.uuid.empty() ? sp.uuid : sp.ref);
                }

                for (const std::string& fkey : failing_part_keys) {
                    const auto dit = key_to_display.find(fkey);
                    rec.thermally_penalized_parts.push_back(dit != key_to_display.end() ? dit->second : fkey);
                    const double over = failing_part_overshoot_c[fkey];
                    const double resid = std::max(0.0, failing_part_residual_c[fkey]);
                    for (auto& wsp : working_part_specs) {
                        const std::string& wkey = !wsp.uuid.empty() ? wsp.uuid : wsp.ref;
                        if (wkey == fkey) {
                            wsp.margin_c += std::max(over, resid) + 2.0;
                            break;
                        }
                    }

                    // Add/increase soft hotspot repulsion between failing part and nearest active heater.
                    const auto fit = part_pos_yup.find(fkey);
                    if (fit == part_pos_yup.end()) continue;
                    std::string nearest_heater;
                    double best_dist = std::numeric_limits<double>::infinity();
                    for (const std::string& hkey : heat_source_keys) {
                        if (hkey == fkey) continue;
                        const auto hit = part_pos_yup.find(hkey);
                        if (hit == part_pos_yup.end()) continue;
                        const double d = norm(hit->second - fit->second);
                        if (d < best_dist) {
                            best_dist = d;
                            nearest_heater = hkey;
                        }
                    }
                    if (!nearest_heater.empty()) {
                        const std::pair<std::string, std::string> key =
                            (fkey < nearest_heater) ? std::make_pair(fkey, nearest_heater)
                                                    : std::make_pair(nearest_heater, fkey);
                        const double step = std::max(3000.0, 0.25 * board_span);
                        const double target_dist =
                            std::min(board_span * 0.85,
                                     std::max(best_dist + step, thermal_repulsion_um[key] + step));
                        thermal_repulsion_um[key] = target_dist;
                    }
                }
            }

            if ((did_widen || did_stitch_vias) && did_replace) {
                rec.correction_action = CorrectionAction::WidenAndRePlace;
                rec.correction_reason =
                    "escalated failing net width/via floor(s) and triggered thermal re-placement with "
                    "real-copper feedback and strengthened hotspot repulsion";
                need_place = true;
            } else if (did_widen) {
                rec.correction_action = CorrectionAction::WidenAndReroute;
                rec.correction_reason = did_stitch_vias
                    ? "surgical widen-and-reroute plus parallel transition via stitching on failing copper net(s); preserved legal placement"
                    : "surgical widen-and-reroute on failing copper net(s); preserved legal placement";
                need_place = false;
            } else if (did_stitch_vias) {
                rec.correction_action = CorrectionAction::StitchViasAndReroute;
                rec.correction_reason =
                    "surgical parallel via-stitching escalation for single-via ampacity bottleneck(s); preserved legal placement";
                need_place = false;
            } else if (did_replace) {
                rec.correction_action = CorrectionAction::RePlaceThermal;
                rec.correction_reason =
                    "re-placing with real-copper feedback, escalated thermal weights, and hotspot repulsion";
                need_place = true;
            } else {
                // No actionable correction remains (e.g., thermal violation under PlacementMode::Off
                // or net width already saturated at max_trace_width_um).
                rec.correction_action = CorrectionAction::None;
                rec.correction_reason =
                    "no further correction available within bounds; terminating as uncorrectable";
                res.verdict = LoopVerdict::Uncorrectable;
                res.recommended_exit_code = 1;
                res.unmet_requirements = rec.unmet;
                res.rounds.push_back(std::move(rec));
                break;
            }
        } else {
            rec.correction_action = CorrectionAction::None;
            rec.correction_reason = "max_rounds exhausted with unmet requirements";
            res.verdict = LoopVerdict::Uncorrectable;
            res.recommended_exit_code = 1;
            res.unmet_requirements = rec.unmet;
        }

        res.rounds.push_back(std::move(rec));
    }

    // Check the rules of the user on the last placement. No round sees this result, thus it
    // does not change the placement or the routing.
    if (options.placement_mode != PlacementMode::Off && !options.floorplan.empty()) {
        res.floorplan_rules =
            check_floorplan_rules(current_pcb, options.floorplan, rules_ptr, base_placer_opt);
        for (const auto& r : res.floorplan_rules.rules) {
            if (!r.hard || r.state != FloorplanRuleState::NotMet) continue;
            const double actual = r.measured.value_or(0.0), limit = r.limit.value_or(0.0);
            res.unmet_requirements.push_back(
                {unmet_requirement_kind_name(UnmetRequirementKind::Floorplan), r.subject,
                 r.rule + ": " + r.reason, actual, limit, actual - limit, r.unit});
        }
        if (res.floorplan_rules.hard_rule_broken()) {
            res.verdict = LoopVerdict::Uncorrectable;
            res.recommended_exit_code = 1;
        }
    }
    if (rule_areas_rep) {
        refresh_rule_area_outside_parts(current_placement, *rule_areas_rep);
        res.rule_areas = std::move(rule_areas_rep);
    }

    // 6. Lossless .kicad_pcb write-back with winning poses + winning copper/vias/zones.
    if (options.write_back_pcb && !pcb.raw_text.empty()) {
        std::vector<std::string> write_errors;
        res.final_pcb_text = write_placed_routed_kicad_pcb(
            pcb, current_moves, res.final_router_board, res.final_route_result,
            options.replace_existing_copper, &write_errors, res.layout_zones);
        if (!write_errors.empty() && res.error.empty()) {
            res.error = write_errors.front();
        }
        if (!res.final_pcb_text.empty() && options.place_designators &&
            options.placement_mode != PlacementMode::Off && !current_moves.empty()) {
            DesignatorPlacementOptions dopt = options.designator_options;
            dopt.edge_clearance_um = std::max({dopt.edge_clearance_um, br.edge_clearance_um,
                                               options.router_options.edge_clearance_um});
            const DesignatorPlacementResult dpr =
                place_reference_designators(res.final_pcb_text, current_moves, dopt);
            if (dpr.ok) {
                res.final_pcb_text = dpr.pcb_text;
                res.designators = dpr.report;
            }
        }
        if (!res.final_pcb_text.empty()) {
            for (const auto& f : lost_via_protection(pcb, res.final_pcb_text))
                res.notes.push_back(f.code + ": " + f.message);
        }
    } else if (options.place_designators && options.placement_mode != PlacementMode::Off &&
               !current_moves.empty() && !current_pcb.raw_text.empty()) {
        DesignatorPlacementOptions dopt = options.designator_options;
        dopt.edge_clearance_um = std::max({dopt.edge_clearance_um, br.edge_clearance_um,
                                           options.router_options.edge_clearance_um});
        const DesignatorPlacementResult dpr =
            place_reference_designators(current_pcb.raw_text, current_moves, dopt);
        if (dpr.ok) {
            res.designators = dpr.report;
        }
    }

    // Copper trials compare routes at the same placement. Moving the parts can itself
    // lose connections. Only an incomplete route needs a second run without the targets.
    if (options.layout_templates && !base_floorplan.layout.targets.empty() && !res.rounds.empty() &&
        res.error.empty() && !res.final_route_result.stopped_early) {
        auto& last = res.rounds.back();
        if (last.layout && last.layout->stopped.empty() && last.connections_routed < last.connections) {
            auto plain = options;
            plain.layout_templates.reset();
            auto control = run_place_route_verify_loop(pcb, plain);
            if (!control.rounds.empty() && control.error.empty() && !control.final_route_result.stopped_early) {
                auto& ordinary = control.rounds.back();
                if (ordinary.connections == last.connections && ordinary.connections_routed > last.connections_routed &&
                    ordinary.verifier_violations <= last.verifier_violations &&
                    ordinary.placement_violations <= last.placement_violations) {
                    // Keep the measurements of the rejected placement in the report. The
                    // returned board, route, checks and thermal results all belong to the control.
                    ordinary.layout = std::move(last.layout);
                    ordinary.layout->released = true;
                    ordinary.layout->release_reason = "the layout trial routed " + std::to_string(last.connections_routed) +
                        " connections and the control routed " + std::to_string(ordinary.connections_routed);
                    return control;
                }
            }
        }
    }
    if (options.closure && !grid_candidate && res.error.empty()) {
        auto search = *options.closure;
        search.decaps.insert(search.decaps.end(), hinges.begin(), hinges.end());
        // Keep the pin functions that the hinge assigned during refinement.
        if (!options.decap_limits) snapshot = closure_snapshot(current_placer_board);
        PlaceRouteLoopResult trial;
        auto* active = &res;
        bool first = true;
        auto route = [&](const PlacementSnapshot& next) -> std::optional<std::string> {
            if (first) {
                first = false;
            } else {
                auto candidate = current_placer_board;
                apply_closure_pose(candidate, next);
                if (!verify_placement_legality(candidate, base_floorplan, base_placer_opt, &initial_placer_board).ok)
                    return {};
                trial = run_loop(pcb, options, &candidate);
                active = &trial;
            }
            if (!active->error.empty() || active->rounds.empty() || active->final_pcb_text.empty() ||
                active->final_route_result.stopped_early || active->floorplan_rules.hard_rule_broken())
                return {};
            const auto& r = active->rounds.back();
            if (!r.placement_legal || r.verifier_violations || r.connections_off_board) return {};
            return active->final_pcb_text;
        };
        auto verify = [&](const PlacementSnapshot& next, std::string_view text) -> std::optional<ClosureScore> {
            if (text != active->final_pcb_text) return {};
            const auto& r = active->rounds.back();
            if (active == &trial) {
                const auto& old = res.rounds.back();
                if (r.connections_routed < old.connections_routed) return {};
                for (const auto& u : active->unmet_requirements) {
                    if (u.kind == unmet_requirement_kind_name(UnmetRequirementKind::UnroutedConnection)) continue;
                    if (std::none_of(res.unmet_requirements.begin(), res.unmet_requirements.end(), [&](const auto& v) {
                            return v.kind == u.kind && v.target == u.target && u.delta_value <= v.delta_value;
                        })) return {};
                }
            }
            // Compare the first route with the input and each trial with
            // the last accepted board. A removed finding cannot come back.
            std::optional<KiCadPcb> incumbent;
            if (active == &trial) incumbent = read_kicad_pcb(res.final_pcb_text);
            NativePlanInputs inputs{incumbent ? *incumbent : pcb, options.design_rules.value_or(KiCadDesignRules{}), {},
                                    options.closure_project, options.raw_dru_text};
            PlacementConnectivity check{active->final_router_board};
            ClosureScore score;
            score.new_drc = new_placement_violations(inputs, active->final_pcb_text, &check);
            score.connections = r.connections;
            score.vias = r.vias;
            score.length_nm = std::llround(r.total_length_mm * 1e6);
            score.opens_by_net = std::move(check.opens);
            for (const auto& entry : score.opens_by_net) score.opens += entry.second;
            score.escape = escape_pad(next, score, search.room_radius_nm);
            return score;
        };
        const auto result = run_placement_closure(snapshot, search, route, verify, [&] { res = std::move(trial); });
        std::string note = "Placement closure:";
        for (const auto& step : result.trace) {
            if (step.accepted) note += " " + std::string(closure_arm_name(step.arm));
        }
        res.notes.push_back(note + ", trials " + std::to_string(result.trace.size()) +
                            ", KiCad opens " + std::to_string(result.score.opens));
    }
    return res;
}

PlaceRouteLoopResult run_place_route_verify_loop(
    const KiCadPcb& pcb, const PlaceRouteLoopOptions& options) {
    if (options.closure && (options.max_rounds != 1 || options.router_options.time_limit_s > 0 ||
                            options.gpu_placer || !options.write_back_pcb || options.layout_templates ||
                            options.placement_mode == PlacementMode::Off))
        throw std::invalid_argument("Closure needs one CPU placement and routing round without a time limit");
    return run_loop(pcb, options, nullptr);
}

PlaceRouteLoopResult run_place_route_verify_loop_from_text(
    std::string_view pcb_text,
    const PlaceRouteLoopOptions& options) {
    try {
        const KiCadPcb pcb = read_kicad_pcb(pcb_text);
        return run_place_route_verify_loop(pcb, options);
    } catch (const std::exception& ex) {
        PlaceRouteLoopResult res;
        res.verdict = LoopVerdict::InvalidInput;
        res.recommended_exit_code = 2;
        res.max_rounds = options.max_rounds;
        res.error = std::string("failed to parse .kicad_pcb: ") + ex.what();
        return res;
    }
}

// ---------------------------------------------------------------------------
// Baseline comparison helpers
// ---------------------------------------------------------------------------

PlaceRouteLoopBaselineMetrics evaluate_place_route_baseline(
    const KiCadPcb& pcb,
    const PlaceRouteLoopOptions& options,
    std::string_view label,
    bool run_non_thermal_placer) {
    PlaceRouteLoopOptions bopt = options;
    bopt.max_rounds = 1;
    bopt.write_back_pcb = false;
    if (run_non_thermal_placer) {
        if (bopt.placement_mode == PlacementMode::Off) bopt.placement_mode = PlacementMode::All;
        bopt.thermal_placement_options.thermal_weight = 0.0;
    } else {
        bopt.placement_mode = PlacementMode::Off;
    }
    const PlaceRouteLoopResult bres = run_place_route_verify_loop(pcb, bopt);
    return metrics_from_loop_result(label, bres);
}

PlaceRouteLoopComparison compare_place_route_loop_baselines(
    const KiCadPcb& pcb,
    const PlaceRouteLoopOptions& options,
    const PlaceRouteLoopResult& loop_result) {
    PlaceRouteLoopComparison cmp;
    cmp.loop_result = metrics_from_loop_result("thermal_loop", loop_result);
    cmp.designer_baseline =
        evaluate_place_route_baseline(pcb, options, "designer_placement", /*run_non_thermal_placer=*/false);
    cmp.non_thermal_baseline =
        evaluate_place_route_baseline(pcb, options, "non_thermal_placer", /*run_non_thermal_placer=*/true);
    return cmp;
}

// ---------------------------------------------------------------------------
// Deterministic locale-independent JSON report
// ---------------------------------------------------------------------------

std::string format_place_route_loop_json(const PlaceRouteLoopResult& result) {
    std::ostringstream os;
    os.imbue(std::locale::classic());

    os << "{";
    os << "\"schema_version\":" << result.schema_version << ",";
    os << "\"verdict\":\"" << loop_verdict_name(result.verdict) << "\",";
    os << "\"recommended_exit_code\":" << result.recommended_exit_code << ",";
    os << "\"temperatures_are_simulated\":"
       << (result.assumptions.temperatures_are_simulated ? "true" : "false") << ",";
    os << "\"disclaimer\":\"" << json_escape(result.assumptions.disclaimer) << "\",";
    os << "\"simulation_note\":\"" << json_escape(result.assumptions.simulation_note) << "\",";
    if (!result.error.empty()) {
        os << "\"error\":\"" << json_escape(result.error) << "\",";
    }
    os << "\"rounds_run\":" << result.rounds_run << ",";
    os << "\"max_rounds\":" << result.max_rounds << ",";
    if (result.gpu_placement) os << "\"gpu_placement\":" << result.gpu_placement->to_json() << ",";
    if (result.placement_spacing) os << "\"spacing\":" << result.placement_spacing->to_json() << ",";
    if (result.input_signals) os << "\"input_pin_groups\":" << result.input_signals->to_json() << ",";
    if (result.designators) os << "\"designators\":" << result.designators->to_json() << ",";
    os << "\"region_count\":" << result.region_count << ",";
    os << "\"region_other_parts\":" << result.region_other_parts << ",";

    // Explicit assumptions block.
    os << "\"assumptions\":{";
    os << "\"temperatures_are_simulated\":"
       << (result.assumptions.temperatures_are_simulated ? "true" : "false") << ",";
    os << "\"copper_thickness_source\":\"" << json_escape(result.assumptions.copper_thickness_source) << "\",";
    os << "\"ambient_c\":" << fmt_num(result.assumptions.ambient_c, 2) << ",";
    if (const auto& loss = result.final_thermal_dc.assumptions.surface_loss) {
        os << "\"surface_loss\":" << loss->to_json() << ",";
    } else {
        os << "\"film_coeff_w_m2k\":" << fmt_num(result.assumptions.film_coeff_w_m2k, 2) << ",";
    }
    if (const auto& fa = result.final_thermal_dc.assumptions.forced_air) {
        os << "\"forced_air\":" << fa->to_json() << ",";
    }
    os << "\"placement_film_coeff_w_m2k\":"
       << fmt_num(result.assumptions.placement_film_coeff_w_m2k, 2) << ",";
    os << "\"airflow\":\"" << json_escape(result.assumptions.airflow) << "\",";
    os << "\"default_temp_rise_c\":" << fmt_num(result.assumptions.default_temp_rise_c, 2) << ",";
    os << "\"via_plating_um\":" << fmt_num(result.assumptions.via_plating_um, 2) << ",";
    os << "\"part_data_provenance\":\"" << json_escape(result.assumptions.part_data_provenance) << "\",";
    os << "\"operating_power\":[";
    for (std::size_t i = 0; i < result.assumptions.operating_power.size(); ++i) {
        if (i) os << ',';
        os << operating_power_json(result.assumptions.operating_power[i]);
    }
    os << "],";
    os << "\"correction_policy\":\"" << json_escape(result.assumptions.correction_policy) << "\",";
    os << "\"correction_policy_rationale\":\""
       << json_escape(result.assumptions.correction_policy_rationale) << "\",";
    os << "\"layers\":[";
    for (std::size_t i = 0; i < result.assumptions.layers.size(); ++i) {
        if (i > 0) os << ",";
        const auto& l = result.assumptions.layers[i];
        os << "{\"layer\":\"" << json_escape(l.layer_name) << "\","
           << "\"copper_order\":" << l.copper_order << ","
           << "\"is_outer\":" << (l.is_outer ? "true" : "false") << ","
           << "\"thickness_um\":" << fmt_num(l.thickness_um, 3) << ","
           << "\"thickness_oz\":" << fmt_num(l.thickness_oz, 3) << ","
           << "\"source\":\"" << thickness_source_name(l.source) << "\"}";
    }
    os << "],\"validation_comparison\":" << recorded_thermal_validation_summary().to_json() << "},";

    // Round-by-round history.
    os << "\"rounds\":[";
    for (std::size_t ri = 0; ri < result.rounds.size(); ++ri) {
        if (ri > 0) os << ",";
        const auto& r = result.rounds[ri];
        os << "{";
        os << "\"round\":" << r.round << ",";
        os << "\"placement_ran\":" << (r.placement_ran ? "true" : "false") << ",";
        os << "\"connectors\":" << connector_placements_json(r.connectors) << ",";
        if (r.decoupling) os << "\"decoupling\":" << r.decoupling->to_json() << ",";
        if (r.layout) os << "\"datasheet_layout\":" << r.layout->to_json() << ",";
        if (r.layout_copper) os << "\"datasheet_copper\":" << r.layout_copper->to_json() << ",";
        os << "\"placement_legal\":" << (r.placement_legal ? "true" : "false") << ",";
        os << "\"placement_violations\":" << r.placement_violations << ",";
        os << "\"hpwl_mm\":" << fmt_num(r.hpwl_mm, 4) << ",";
        os << "\"connections\":" << r.connections << ",";
        os << "\"connections_routed\":" << r.connections_routed << ",";
        os << "\"connections_off_board\":" << r.connections_off_board << ",";
        os << "\"verifier_violations\":" << r.verifier_violations << ",";
        os << "\"vias\":" << r.vias << ",";
        os << "\"total_length_mm\":" << fmt_num(r.total_length_mm, 4) << ",";
        os << "\"expansions\":" << r.expansions << ",";
        os << "\"max_predicted_rise_c\":" << fmt_num(r.max_predicted_rise_c, 3) << ",";
        os << "\"max_solved_rise_c\":" << fmt_num(r.max_solved_rise_c, 3) << ",";
        os << "\"max_predicted_vs_solved_residual_c\":"
           << fmt_num(r.max_predicted_vs_solved_residual_c, 3) << ",";
        os << "\"max_copper_temp_c\":" << fmt_num(r.max_copper_temp_c, 3) << ",";
        os << "\"total_joule_w\":" << fmt_watts(r.total_joule_w) << ",";
        os << "\"total_part_power_w\":" << fmt_watts(r.total_part_power_w) << ",";
        os << "\"total_heat_w\":" << fmt_watts(r.total_part_power_w + r.total_joule_w) << ",";
        os << "\"correction_action\":\"" << correction_action_name(r.correction_action) << "\",";
        os << "\"correction_reason\":\"" << json_escape(r.correction_reason) << "\",";

        if (!r.bypass_trials.empty()) os << "\"bypass_trials\":" << format_bypass_trials_json(r.bypass_trials) << ",";
        os << "\"parallel_vias_added\":" << r.parallel_vias_added << ",";
        os << "\"widened_nets\":[";
        for (std::size_t i = 0; i < r.widened_nets.size(); ++i) {
            if (i > 0) os << ",";
            os << "\"" << json_escape(r.widened_nets[i]) << "\"";
        }
        os << "],";
        os << "\"via_stitched_nets\":[";
        for (std::size_t i = 0; i < r.via_stitched_nets.size(); ++i) {
            if (i > 0) os << ",";
            os << "\"" << json_escape(r.via_stitched_nets[i]) << "\"";
        }
        os << "],";

        os << "\"thermally_penalized_parts\":[";
        for (std::size_t i = 0; i < r.thermally_penalized_parts.size(); ++i) {
            if (i > 0) os << ",";
            os << "\"" << json_escape(r.thermally_penalized_parts[i]) << "\"";
        }
        os << "],";

        os << "\"copper_checks\":{";
        os << "\"all_passed\":" << (r.copper_checks.all_passed ? "true" : "false") << ",";
        os << "\"checked_count\":" << r.copper_checks.checked_count << ",";
        os << "\"passed_count\":" << r.copper_checks.passed_count << ",";
        os << "\"failed_count\":" << r.copper_checks.failed_count << ",";
        os << "\"entries\":[";
        for (std::size_t ci = 0; ci < r.copper_checks.entries.size(); ++ci) {
            if (ci > 0) os << ",";
            const auto& e = r.copper_checks.entries[ci];
            os << "{\"net\":\"" << json_escape(e.net) << "\","
               << "\"passed\":" << (e.passed ? "true" : "false") << ","
               << "\"routed_complete\":" << (e.routed_complete ? "true" : "false") << ","
               << "\"solver_connected\":" << (e.solver_connected ? "true" : "false") << ","
               << "\"design_current_a\":" << fmt_num(e.design_current_a, 4) << ","
               << "\"allowed_temp_rise_c\":" << fmt_num(e.allowed_temp_rise_c, 2) << ","
               << "\"target_width_um\":" << fmt_num(e.target_width_um, 2) << ","
               << "\"min_routed_width_um\":" << fmt_num(e.min_routed_width_um, 2) << ","
               << "\"max_routed_width_um\":" << fmt_num(e.max_routed_width_um, 2) << ","
               << "\"narrowest_layer\":\"" << json_escape(e.narrowest_layer) << "\","
               << "\"narrowest_layer_thickness_um\":" << fmt_num(e.narrowest_layer_thickness_um, 2) << ","
               << "\"min_segment_ampacity_a\":" << fmt_num(e.min_segment_ampacity_a, 4) << ","
               << "\"via_count\":" << e.via_count << ","
               << "\"required_via_count\":" << e.required_via_count << ","
               << "\"per_via_ampacity_a\":" << fmt_num(e.per_via_ampacity_a, 4) << ","
               << "\"equivalent_width_um\":" << fmt_num(e.equivalent_width_um, 2) << ","
               << "\"bottleneck_ampacity_a\":" << fmt_num(e.bottleneck_ampacity_a, 4) << ","
               << "\"voltage_drop_mv\":" << fmt_num(e.voltage_drop_v * 1000.0, 3) << ","
               << "\"total_joule_w\":" << fmt_num(e.total_joule_w, 5) << ","
               << "\"copper_temp_rise_c\":" << fmt_num(e.copper_temp_rise_c, 3) << ","
               << "\"recommended_width_um\":" << fmt_num(e.recommended_width_um, 2) << ","
               << "\"failure_reason\":\"" << json_escape(e.failure_reason) << "\"}";
        }
        os << "]},";

        os << "\"part_thermals\":[";
        for (std::size_t pi = 0; pi < r.part_thermals.size(); ++pi) {
            if (pi > 0) os << ",";
            const auto& pt = r.part_thermals[pi];
            os << "{\"ref\":\"" << json_escape(pt.ref) << "\","
               << "\"power_w\":" << fmt_watts(pt.power_w) << ","
               << "\"predicted_rise_c\":" << fmt_num(pt.predicted_rise_c, 3) << ","
               << "\"solved_rise_c\":" << fmt_num(pt.solved_rise_c, 3) << ","
               << "\"solved_temp_c\":" << fmt_num(pt.solved_temp_c, 3) << ","
               << "\"residual_c\":" << fmt_num(pt.residual_c, 3) << ","
               << "\"temp_limit_c\":";
            if (pt.temp_limit_c) os << fmt_num(*pt.temp_limit_c, 2);
            else os << "null";
            if (pt.package) os << ",\"package\":" << pt.package->to_json();
            os << ",\"overshoot_c\":" << fmt_num(pt.overshoot_c, 3) << ","
               << "\"passed\":" << (pt.passed ? "true" : "false") << ","
               << "\"simulated\":true}";
        }
        os << "]";
        os << "}";
    }
    os << "],";

    // Unmet requirements.
    os << "\"unmet_requirements\":[";
    for (std::size_t ui = 0; ui < result.unmet_requirements.size(); ++ui) {
        if (ui > 0) os << ",";
        const auto& u = result.unmet_requirements[ui];
        os << "{\"kind\":\"" << json_escape(u.kind) << "\","
           << "\"target\":\"" << json_escape(u.target) << "\","
           << "\"detail\":\"" << json_escape(u.detail) << "\","
           << "\"actual\":" << fmt_num(u.actual_value, 4) << ","
           << "\"limit\":" << fmt_num(u.limit_value, 4) << ","
           << "\"delta\":" << fmt_num(u.delta_value, 4) << ","
           << "\"unit\":\"" << json_escape(u.unit) << "\"}";
    }
    os << "]";

    if (!result.floorplan_rules.rules.empty())
        os << ",\"floorplan_rules\":" << result.floorplan_rules.to_json();
    if (result.rule_areas)
        os << ",\"rule_areas\":" << result.rule_areas->to_json();

    if (!result.notes.empty()) {
        os << ",\"notes\":[";
        for (std::size_t i = 0; i < result.notes.size(); ++i)
            os << (i ? "," : "") << "\"" << json_escape(result.notes[i]) << "\"";
        os << "]";
    }
    if (!result.assumptions.identity_notes.empty()) {
        os << ",\"identity_notes\":[";
        for (std::size_t i = 0; i < result.assumptions.identity_notes.size(); ++i)
            os << (i ? "," : "") << "\"" << json_escape(result.assumptions.identity_notes[i]) << "\"";
        os << "]";
    }
    if (!result.assumptions.ambiguous_rules.empty()) {
        os << ",\"ambiguous_rules\":[";
        for (std::size_t i = 0; i < result.assumptions.ambiguous_rules.size(); ++i)
            os << (i ? "," : "") << "\"" << json_escape(result.assumptions.ambiguous_rules[i]) << "\"";
        os << "]";
    }

    if (result.final_thermal_dc.analysis)
        os << ",\"thermal_analysis\":" << result.final_thermal_dc.analysis->to_json();

    // Optional baseline comparison.
    if (result.comparison) {
        os << ",\"comparison\":{";
        os << "\"loop_result\":";
        append_baseline_json(os, result.comparison->loop_result);
        if (result.comparison->designer_baseline) {
            os << ",\"designer_baseline\":";
            append_baseline_json(os, *result.comparison->designer_baseline);
        }
        if (result.comparison->non_thermal_baseline) {
            os << ",\"non_thermal_baseline\":";
            append_baseline_json(os, *result.comparison->non_thermal_baseline);
        }
        os << "}";
    }
    if (result.kicad_rules) os << ",\"kicad_rules\":" << result.kicad_rules->to_json();

    os << "}";
    return os.str();
}

}  // namespace kr
