// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/auto_part_move.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <tuple>

#include "board_shapes.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/length_match.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/topology_lock.hpp"

namespace kr {
namespace {

void require(bool test, const std::string& reason) {
    if (!test) throw std::invalid_argument(reason);
}

std::int64_t nm(double um) {
    const auto n = um * 1000;
    require(std::isfinite(n) && std::abs(n) <= 2147483647 && std::abs(n - std::round(n)) < 1e-5,
            "Invalid coordinate or grid resolution");
    return std::llround(n);
}

bool same(Vec2 a, Vec2 b) { return norm(a - b) < kZeroGap; }

std::string mm(double um) {
    const auto n = nm(um);
    const auto magnitude = std::abs(n);
    std::string text = n < 0 ? "-" : "";
    text += std::to_string(magnitude / 1000000);
    text.push_back('.');
    text += std::to_string(1000000 + magnitude % 1000000).substr(1);
    return text;
}

struct End {
    std::size_t track;
    bool start;
    Vec2 anchor;
};

std::vector<End> attached(const KiCadPcb& pcb, const KiCadFootprint& part, const AutoPartMoveOptions& opt) {
    std::vector<End> ends;
    auto nets = opt.protected_nets;
    auto locked = opt.rigid_track_uuids;
    std::vector<std::string> warnings;
    for (const auto& group : read_protected_nets_from_pcb(pcb, &warnings)) {
        nets.insert(group.nets.begin(), group.nets.end());
        locked.insert(group.locked_segment_uuids.begin(), group.locked_segment_uuids.end());
    }
    for (const auto& tune : read_tuned_spans_from_pcb(pcb, &warnings)) {
        nets.insert(tune.tuned_net);
        locked.insert(tune.locked_segment_uuids.begin(), tune.locked_segment_uuids.end());
    }
    auto pairs = read_pair_intents_from_pcb(pcb, &warnings);
    require(warnings.empty(), "Cannot read protected tracks");
    for (const auto& pair : discover_diff_pairs_by_name(pcb)) pairs.push_back(pair);
    for (const auto& pad : part.pads) {
        require(!pad.locked, "Locked pad " + pad.pad_number);
        require(!nets.contains(pad.net_name), "Protected net " + pad.net_name);
        for (const auto& pair : pairs)
            require(pair.net_p != pad.net_name && pair.net_n != pad.net_name,
                    "Protected differential pair " + pad.net_name);
        const auto shape = pad.copper_shape_world();
        for (const auto& via : pcb.vias)
            for (const auto& layer : pad.copper_layers)
                require(!via.spans_layer(layer) || !shapes_connect(shape, Shape::circle(via.position_um, via.size_um / 2)),
                        "Fixed via " + via.uuid);
        for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
            const auto& s = pcb.segments[i];
            if (!pad.on_layer(s.layer) || s.net_name != pad.net_name ||
                !shapes_connect(shape, Shape::capsule(s.start_um, s.end_um, s.width_um / 2))) continue;
            require(!s.locked && !locked.contains(s.uuid), "Locked track " + s.uuid);
            const bool start = point_in_shape(s.start_um, shape);
            require(start != point_in_shape(s.end_um, shape), "Ambiguous pad contact " + s.uuid);
            const auto p = start ? s.start_um : s.end_um;
            for (const auto& other : pcb.segments)
                require(&s == &other || s.layer != other.layer ||
                        dist_point_segment(p, other.start_um, other.end_um) > kZeroGap,
                        "Fixed branch " + s.uuid);
            require(std::none_of(ends.begin(), ends.end(), [i](const End& e) { return e.track == i; }),
                    "Both ends are on the part");
            ends.push_back({i, start, start ? s.end_um : s.start_um});
        }
    }
    require(!ends.empty(), "No attached track");
    return ends;
}

// Replace only the coordinate atoms. A fixed end, a bend and a via never enter the edit list.
std::string translate(const KiCadPcb& pcb, const KiCadFootprint& part, const std::vector<End>& ends, Vec2 delta) {
    std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> changes;
    const auto change = [&](std::size_t index, const char* key, Vec2 p) {
        const auto nodes = pcb.root.items.at(index).find_all(key);
        require(nodes.size() == 1 && nodes.front()->size() >= 3, "Ambiguous coordinates");
        const auto& fields = nodes.front()->items;
        changes.emplace(fields[1].byte_start, std::pair{fields[1].byte_end, mm(p.x + delta.x)});
        changes.emplace(fields[2].byte_start, std::pair{fields[2].byte_end, mm(p.y + delta.y)});
    };
    change(part.top_level_index, "at", part.position_um);
    for (const auto& e : ends) {
        const auto& s = pcb.segments[e.track];
        change(s.top_level_index, e.start ? "start" : "end", e.start ? s.start_um : s.end_um);
    }
    auto text = pcb.raw_text;
    for (const auto& [pos, value] : changes) text.replace(pos, value.first - pos, value.second);
    return text;
}

// Item 500 checks a two-leg path. Keepouts have no copper. Check them on the full
// board and omit only these rule areas from the view for the span comparison.
using Spans = std::vector<SpanTopology>;
Spans spans(KiCadPcb pcb, const std::vector<End>& ends) {
    std::erase_if(pcb.root.items, [](const KiCadSExpr& n) { return n.is_list && n.head() == "zone" && n.find("keepout"); });
    Spans result;
    for (const auto& e : ends) {
        const auto& leg = pcb.segments[e.track];
        const KiCadSegment* next = nullptr;
        for (const auto& s : pcb.segments) {
            if (&s == &leg || s.layer != leg.layer || s.net_name != leg.net_name ||
                (!same(s.start_um, e.anchor) && !same(s.end_um, e.anchor))) continue;
            require(!next, "Fixed branch " + leg.uuid);
            next = &s;
        }
        if (!next) {
            bool anchored = false;
            for (const auto& fp : pcb.footprints)
                for (const auto& pad : fp.pads)
                    anchored |= pad.net_name == leg.net_name && pad.on_layer(leg.layer) &&
                                point_in_shape(e.anchor, pad.copper_shape_world());
            for (const auto& via : pcb.vias)
                anchored |= via.net_name == leg.net_name && via.spans_layer(leg.layer) && same(via.position_um, e.anchor);
            require(anchored, "No fixed anchor " + leg.uuid);
            continue;
        }
        auto span = span_topology(pcb, leg.uuid, next->uuid);
        span.anchors_nm[0] = {};  // Only the selected pad can move. Keep its contact identity.
        result.push_back(std::move(span));
    }
    return result;
}

struct Copper {
    std::string net, id;
    std::vector<std::string> layers;
    Shape shape;
    double clearance;
    bool pad;
    std::optional<Shape> hole{};
};

struct Audit {
    std::multiset<std::string> violations;
    std::set<std::pair<std::size_t, std::size_t>> contacts;
    std::vector<Copper> copper;
};

// The CPU verifier checks routes. Also check the pads against each other, the
// board edges and the pad keepouts. Compare every physical contact by object.
Audit audit(const KiCadPcb& pcb, const KiCadDesignRules* rules) {
    const auto placement = extract_placement_board(pcb);
    require(placement.has_outline(), "No board outline");
    Audit audit;
    auto& issues = audit.violations;
    for (const auto& v : check_placement_legality(placement, rules).violations) {
        require(v.kind != PlacementViolationKind::RuleNotEvaluated, v.detail);
        auto id = std::string(placement_violation_kind_to_string(v.kind)) + " " + v.part_ref;
        for (const auto* field : {&v.other_ref, &v.part_uuid, &v.other_uuid, &v.rule})
            if (!field->empty()) id += " " + *field;
        issues.insert(id);
    }
    auto board = build_verifier_board_from_kicad_pcb(pcb, placement, rules);
    RouterOptions options;
    if (rules) {
        const auto& r = rules->board_rules;
        options.edge_clearance_um = r.min_copper_edge_clearance_um.value_or(options.edge_clearance_um);
        options.hole_clearance_um = r.min_hole_clearance_um.value_or(options.hole_clearance_um);
        options.hole_to_hole_um = r.min_hole_to_hole_um.value_or(options.hole_to_hole_um);
    }
    RouteResult route;
    route.nets.resize(board.nets.size());
    auto& items = audit.copper;
    const auto flip = [](Vec2 p) { return Vec2{p.x, -p.y}; };
    for (const auto& s : pcb.segments) {
        const int ni = board.net_index(s.net_name), li = board.layer_index(s.layer);
        require(ni >= 0 && li >= 0 && s.width_um > 0 && !same(s.start_um, s.end_um), "Invalid track " + s.uuid);
        route.nets.at(ni).wires.push_back({li, s.width_um, {flip(s.start_um), flip(s.end_um)}});
        items.push_back({s.net_name, s.uuid, {s.layer}, Shape::capsule(s.start_um, s.end_um, s.width_um / 2),
                         board.nets.at(ni).clearance, false});
    }
    for (const auto& v : pcb.vias) {
        const int ni = board.net_index(v.net_name);
        require(ni >= 0 && v.via_type == "through" && !v.remove_unused_layers && v.span_layers == pcb.copper_layer_names(),
                "Unsupported via " + v.uuid);
        auto stack = board.vias.front();
        stack.diameter = v.size_um;
        stack.drill = v.drill_um;
        route.nets.at(ni).vias.push_back({static_cast<int>(board.vias.size()), flip(v.position_um)});
        board.vias.push_back(stack);
        items.push_back({v.net_name, v.uuid, v.span_layers, Shape::circle(v.position_um, v.size_um / 2),
                         board.nets.at(ni).clearance, false, Shape::circle(v.position_um, v.drill_um / 2)});
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            const int ni = board.net_index(pad.net_name);
            const auto floor = ni < 0 ? board.default_clearance : board.nets.at(ni).clearance;
            const auto id = fp.reference + "." + pad.pad_number + " " + pad.uuid;
            const auto shape = pad.copper_shape_world();
            items.push_back({pad.net_name, id, pad.copper_layers, shape,
                             std::max(floor, pad.effective_clearance_um(fp).value_or(0)), true, pad.hole_shape_world()});
            for (const auto& ko : placement.keepouts) {
                if (!ko.forbid_pads || !std::any_of(ko.layers.begin(), ko.layers.end(),
                        [&](const auto& layer) { return pad.on_layer(layer); })) continue;
                if (shapes_connect(shape, Shape::polygon(ko.outline_um, ko.cutouts_um)))
                    issues.insert("Pad keepout " + id + " " + ko.name + " " + ko.uuid);
            }
            for (const auto& cutout : placement.cutouts)
                if (dist_shape_shape(shape, cutout) < options.edge_clearance_um + 10)
                    issues.insert("Cutout clearance " + id);
            for (const auto& outline : placement.outlines) {
                for (std::size_t i = 0; i < outline.size(); ++i)
                    if (dist_segment_shape(outline[i], outline[(i + 1) % outline.size()], shape) <
                        options.edge_clearance_um + 10) {
                        issues.insert("Edge clearance " + id);
                        break;
                    }
            }
        }
    }
    std::vector<std::size_t> parent(items.size());
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&](std::size_t i) {
        while (parent[i] != i) i = parent[i];
        return i;
    };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& a = items[i];
        for (std::size_t j = 0; j < i; ++j) {
            const auto& b = items[j];
            if (a.hole && b.hole && dist_shape_shape(*a.hole, *b.hole) < options.hole_to_hole_um + 10)
                issues.insert("Hole separation " + a.id + " / " + b.id);
            if (a.net.empty() || a.net != b.net) {
                const auto min_gap = options.hole_clearance_um + 10;
                if ((a.hole && dist_shape_shape(*a.hole, b.shape) < min_gap) ||
                    (b.hole && dist_shape_shape(*b.hole, a.shape) < min_gap))
                    issues.insert("Hole clearance " + a.id + " / " + b.id);
            }
            if (std::none_of(a.layers.begin(), a.layers.end(), [&](const auto& layer) {
                    return std::find(b.layers.begin(), b.layers.end(), layer) != b.layers.end();
                })) continue;
            if (a.net.empty() || a.net != b.net) {
                if (a.pad && dist_shape_shape(a.shape, b.shape) < std::max(a.clearance, b.clearance) + 10)
                    issues.insert("Pad clearance " + a.id + " / " + b.id);
            } else if (shapes_connect(a.shape, b.shape)) {
                audit.contacts.emplace(j, i);
                parent[root(i)] = root(j);
            }
        }
    }
    std::map<std::string, std::size_t> components;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].net.empty()) continue;
        const auto [it, first] = components.emplace(items[i].net, root(i));
        require(first || it->second == root(i), "Open connection on " + items[i].net);
    }
    for (const auto& v : verify_routes(board, route, options))
        issues.insert(v.what + " nets " + std::to_string(v.net_a) + "/" + std::to_string(v.net_b) +
                      " at " + std::to_string(v.where.x) + "," + std::to_string(-v.where.y) + " um");
    for (const auto& pair : read_pair_intents_from_pcb(pcb)) {
        const auto report = inspect_diff_pair(pcb, pair, rules);
        const auto check = [&](const CheckResult& result, bool specified) {
            require(result.status != CheckStatus::Fail && (!specified || result.status == CheckStatus::Pass),
                    "Differential pair " + pair.name + " " + result.summary);
        };
        check(report.check_length_skew, pair.budgets.skew_limit_um.has_value());
        check(report.check_delay_skew, pair.budgets.skew_limit_ps.has_value());
        check(report.check_uncoupled_length, pair.budgets.uncoupled_length_limit_um.has_value());
        check(report.check_trunk_and_breakout, false);
        check(report.check_impedance_band, pair.budgets.diff_impedance_ohm.has_value());
    }
    return audit;
}

// A moving leg sweeps a triangle. It cannot pass over an obstacle even if
// both end positions are clear. Keep the order of the two ends of the leg.
void check_sweep(const KiCadPcb& pcb, const Audit& before, const std::vector<End>& ends, Vec2 delta) {
    for (const auto& e : ends) {
        const auto& s = pcb.segments[e.track];
        const Vec2 p = e.start ? s.start_um : s.end_um;
        const Vec2 q = p + delta;
        require(dot(p - e.anchor, q - e.anchor) > 0, "The track crosses its anchor");
        const auto sweep = std::abs(cross(p - e.anchor, delta)) < kZeroGap
            ? Shape::capsule(p, q, 0) : Shape::polygon({e.anchor, p, q});
        for (std::size_t i = 0; i < before.copper.size(); ++i) {
            if (i == e.track || before.contacts.contains(std::minmax(i, e.track))) continue;
            const auto& item = before.copper[i];
            if (std::find(item.layers.begin(), item.layers.end(), s.layer) != item.layers.end())
                require(dist_shape_shape(sweep, item.shape) > s.width_um / 2 + kZeroGap,
                        "The track crosses " + item.id);
        }
    }
}

// Use integer grid coordinates. For the same squared radius, try positive X first,
// then positive Y. A limit on the grid radius bounds the memory for the search.
struct Offset {
    int radius2, x, y;
};

std::vector<Offset> candidates(const MovablePart& move, Vec2 origin, double pitch) {
    const auto step = nm(pitch), limit = nm(move.max_displacement_um);
    require(step > 0 && limit >= 0 && !move.region_um.empty(), "Invalid grid, region or displacement limit");
    require(limit / step <= 512, "The displacement limit exceeds 512 grid steps");
    const int count = static_cast<int>(limit / step);
    std::vector<Offset> offsets;
    for (int x = -count; x <= count; ++x) {
        for (int y = -count; y <= count; ++y) {
            const int r2 = x * x + y * y;
            if (r2 && r2 * step * step <= limit * limit &&
                move.region_um.contains(origin + Vec2{x * pitch, y * pitch})) offsets.push_back({r2, x, y});
        }
    }
    std::sort(offsets.begin(), offsets.end(), [](Offset a, Offset b) {
        return std::tuple{a.radius2, -a.x, -a.y} < std::tuple{b.radius2, -b.x, -b.y};
    });
    return offsets;
}

void validate(const KiCadPcb& pcb, const AutoPartMoveOptions& opt) {
    require(pcb.warnings.empty() && pcb.arcs.empty() && !pcb.root.find("generated"), "Unsupported board geometry");
    require(!opt.rules || opt.rules->custom_rules.empty(), "Unsupported custom clearance rule");
    for (const auto& zone : pcb.zones) require(zone.is_keepout, "Copper zone requires a refill");
    std::set<std::string> ids;
    for (const auto& s : pcb.segments)
        require(!s.uuid.empty() && ids.insert(s.uuid).second, "Missing or duplicate track identity");
    for (const auto& node : pcb.root.items) {
        if (!node.is_list) continue;
        if (node.head() == "footprint" || node.head() == "module") {
            for (const auto& child : node.items)
                if (child.is_list && child.head() != "pad")
                    require(child.head() != "zone" && !detail::on_copper_layer(child), "Unsupported footprint copper");
        } else if (node.head() != "segment" && node.head() != "via" && node.head() != "zone") {
            require(!detail::on_copper_layer(node), "Unsupported copper graphic");
        }
    }
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            require((pad.pad_shape == "rect" || pad.pad_shape == "circle" || pad.pad_shape == "oval") &&
                    pad.has_layer_list && !pad.copper_layers.empty() && pad.pad_type != "np_thru_hole", "Unsupported pad " + fp.reference + "." + pad.pad_number);
}

void try_part(AutoPartMoveResult& result, PartMoveReport& report, const MovablePart& move,
              const AutoPartMoveOptions& opt) {
    const auto pcb = read_kicad_pcb(result.board);
    const auto* part = pcb.find_footprint(move.reference);
    require(part && !move.reference.empty() && std::count_if(pcb.footprints.begin(), pcb.footprints.end(),
            [&](const auto& fp) { return fp.reference == move.reference; }) == 1, "Unknown or ambiguous part");
    report.old_um = report.new_um = part->position_um;
    const auto locks = extract_placement_board(pcb).locked_group_members();
    require(!part->locked && !move.fixed && !locks.contains(part->uuid), "Fixed part " + move.reference);
    validate(pcb, opt);
    const auto ends = attached(pcb, *part, opt);
    for (const auto& e : ends)
        require(!locks.contains(pcb.segments[e.track].uuid), "Locked track " + pcb.segments[e.track].uuid);
    const auto before = audit(pcb, opt.rules);
    require(!before.violations.empty(), "No violation");
    const auto paths = spans(pcb, ends);
    const auto offsets = candidates(move, part->position_um, opt.pitch_um);
    require(!offsets.empty(), "No grid position in the region within the displacement limit");
    std::string best;
    std::string reason = "No correction within the displacement limit and region";
    for (const auto& offset : offsets) {
        const Vec2 delta{offset.x * opt.pitch_um, offset.y * opt.pitch_um};
        try {
            auto text = translate(pcb, *part, ends, delta);
            const auto trial = read_kicad_pcb(text);
            const auto after = audit(trial, opt.rules);
            require(after.contacts == before.contacts, "Copper contacts changed");
            std::vector<std::string> added;
            std::set_difference(after.violations.begin(), after.violations.end(),
                                before.violations.begin(), before.violations.end(), std::back_inserter(added));
            if (!added.empty()) {
                reason = "New violation: " + added.front();
                continue;
            }
            if (before.violations.size() - after.violations.size() <= report.corrected.size()) continue;
            for (const auto& e : ends) {
                const auto& leg = trial.segments.at(e.track);
                const auto& old = pcb.segments[e.track];
                require(same(e.start ? leg.end_um : leg.start_um, e.anchor) &&
                        same(e.start ? leg.start_um : leg.end_um, (e.start ? old.start_um : old.end_um) + delta),
                        "Track end or anchor changed");
            }
            check_sweep(pcb, before, ends, delta);
            require(spans(trial, ends) == paths, "The path topology changed");
            best = std::move(text);
            report.corrected.clear();
            std::set_difference(before.violations.begin(), before.violations.end(),
                                after.violations.begin(), after.violations.end(), std::back_inserter(report.corrected));
            report.new_um = part->position_um + delta;
            report.displacement_um = norm(delta);
            if (after.violations.empty()) break;
        } catch (const std::invalid_argument& error) {
            reason = error.what();
        }
    }
    if (best.empty()) report.refusal = reason;
    else result.board = std::move(best);
}

}  // namespace

AutoPartMoveResult auto_part_move(std::string_view input, const AutoPartMoveOptions& options) {
    AutoPartMoveResult result{std::string(input), {}};
    std::set<std::string> seen;
    for (const auto& move : options.parts) {
        auto& report = result.reports.emplace_back();
        report.reference = move.reference;
        try {
            require(seen.insert(move.reference).second, "Duplicate part");
            try_part(result, report, move, options);
        } catch (const std::exception& error) {
            report.refusal = error.what();
        }
    }
    return result;
}

}  // namespace kr
