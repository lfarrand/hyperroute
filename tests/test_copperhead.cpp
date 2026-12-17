// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <numbers>
#include <set>
#include <sstream>

#include "kr/audit_report.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/teardrops.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

void check_import(const Board& board, const KiCadPcb& pcb) {
    REQUIRE(board.pins_not_found.empty());
    const auto layers = pcb.copper_layer_names();
    REQUIRE(layers.size() == board.layers.size());
    for (std::size_t i = 0; i < layers.size(); ++i)
        REQUIRE(layers[i] == board.layers[i].name);

    // These boards have unique pin numbers per part. Paste apertures have no DSN pin.
    std::set<std::pair<std::string, std::string>> remaining;
    for (const auto& part : pcb.footprints)
        for (const auto& pad : part.pads)
            if (!pad.copper_layers.empty())
                REQUIRE(remaining.emplace(part.reference, pad.pad_number).second);
    for (const auto& pin : board.pads) {
        CAPTURE(pin.ref, pin.pin);
        REQUIRE(remaining.erase({pin.ref, pin.pin}) == 1);
        const auto* pad = pcb.find_pad(pin.ref, pin.pin);
        REQUIRE(pad != nullptr);
        REQUIRE(pad->net_name == (pin.net < 0 ? "" : board.nets.at(pin.net).name));
        REQUIRE(norm(pin.pos - Vec2{pad->position_um.x, -pad->position_um.y}) < 0.0011);
        for (std::size_t i = 0; i < layers.size(); ++i)
            REQUIRE(pin.on_layer(static_cast<int>(i)) == pad->on_layer(layers[i]));
    }
    REQUIRE(remaining.empty());
}

Vec2 flip(Vec2 p) { return {p.x, -p.y}; }

RouteResult import_copper(Board& board, const KiCadPcb& pcb) {
    // Submit all tracks and vias so verify_routes checks them against the pads and each other.
    RouteResult candidate;
    candidate.nets.resize(board.nets.size());
    for (const auto& s : pcb.segments) {
        const int layer = board.layer_index(s.layer);
        REQUIRE(layer >= 0);
        auto& net = candidate.nets.at(board.net_index(s.net_name));
        net.wires.push_back({layer, s.width_um, {flip(s.start_um), flip(s.end_um)}});
    }
    for (const auto& v : pcb.vias) {
        ViaPadstack pad;
        pad.diameter = v.size_um;
        pad.drill = v.drill_um;
        pad.top = pad.layer_from = board.layer_index(v.start_layer);
        pad.bot = pad.layer_to = board.layer_index(v.end_layer);
        REQUIRE(pad.top >= 0);
        REQUIRE(pad.bot > pad.top);
        REQUIRE(parse_via_kind(v.via_type, pad.kind));
        // KiCad also uses "blind" for vias with two inner endpoints.
        if (pad.kind == ViaKind::Blind && pcb.is_inner_copper_layer(v.start_layer) &&
            pcb.is_inner_copper_layer(v.end_layer))
            pad.kind = ViaKind::Buried;
        const int index = static_cast<int>(board.vias.size());
        board.vias.push_back(pad);
        candidate.nets.at(board.net_index(v.net_name)).vias.push_back({index, flip(v.position_um)});
    }
    return candidate;
}

FloorplanSpec check_rule(const KiCadPcb& pcb, Board& board, const RouteResult& candidate,
                         PlacerBoard& parts, std::ostream& out) {
    FloorplanSpec floorplan;
    // The test supplies one constraint at a time. The unit for distance is the millimeter.
    const char* rule = std::getenv("KR_MICROBOARD_RULE");
    if (!rule || !*rule) return floorplan;
    std::istringstream input_rule(rule);
    std::string kind, name;
    double mm = 0;
    REQUIRE(static_cast<bool>(input_rule >> kind >> name >> mm));
    REQUIRE(mm > 0);
    if (kind == "capacitor") {
        DecouplingAuditOptions options;
        options.use_canonical_net_names = false;
        options.explicit_supply_nets = {name};
        options.explicit_ground_nets = {"GND"};
        options.check_routed_path_distance = false;
        options.max_distance_mm = mm;
        const auto report = audit_decoupling_proximity(pcb, options);
        REQUIRE(report.decoupling_caps_found == 1);
        out << "checked\t" << report.total_ic_supply_pins_checked << '\n';
        for (const auto& f : report.findings) {
            REQUIRE(f.rule_id == "decoupling-review.decoupling-too-far");
            REQUIRE(f.net_name == name);
            REQUIRE(f.threshold_um == mm * 1000);
            out << "distant\t" << f.ic_ref << '\t' << f.pin_number << '\t' << f.nearest_cap_ref
                << '\t' << f.euclidean_distance_um.value() << '\n';
        }
    } else if (kind == "width") {
        auto& net = board.nets.at(board.net_index(name));
        net.class_name = "intent";
        net.width = mm * 1000;
        RouterOptions strict;
        strict.no_neckdown_classes = {net.class_name};
        for (const auto& v : verify_routes(board, candidate, strict)) {
            REQUIRE(v.what.starts_with("neckdown forbidden on class: width "));
            out << "width\t" << board.nets.at(v.net_a).name << '\t' << v.what << '\n';
        }
    } else if (kind == "west") {
        // For a fixed orientation the east limit of the fence includes the full courtyard width.
        const auto it = std::ranges::find(parts.parts, name, &PlacerPart::ref);
        REQUIRE(it != parts.parts.end());
        const auto box = placer_part_courtyard_world(*it);
        const auto edge = parts.outline_bbox();
        auto& connector = floorplan.blocks.emplace_back();
        connector.name = "west";
        connector.refs = {name};
        connector.hard_fence_exclusive = false;
        const double east = edge.x0 + mm * 1000 + (box.x1 - box.x0);
        connector.hard_fence_um = FloorplanBox{edge.x0, edge.y0, east, edge.y1};
        out << "west_gap\t" << box.x0 - edge.x0 << '\n';
    } else if (kind == "ring") {
        const auto* hole = pcb.find_pad(name, "");
        REQUIRE(hole != nullptr);
        REQUIRE(hole->pad_type == "np_thru_hole");
        // The ring starts at the drill edge. Exclude its owner from the component check.
        const double radius = hole->drill_um / 2 + mm * 1000;
        PlacerKeepout ring;
        ring.name = name;
        for (int i = 0; i < 128; ++i) {
            const double angle = i * 2 * std::numbers::pi / 128;
            ring.polygon_um.push_back(flip(hole->position_um) + Vec2{std::cos(angle), std::sin(angle)} * radius);
        }
        parts.keepouts.push_back(ring);
        const auto removed = std::erase_if(parts.parts, [&](const auto& part) { return part.ref == name; });
        REQUIRE(removed == 1);
    } else {
        REQUIRE(kind == "separation");
        FloorplanBlock a, b;
        a.name = name;
        REQUIRE(static_cast<bool>(input_rule >> b.name));
        for (auto* block : {&a, &b}) {
            block->refs.resize(2);
            REQUIRE(static_cast<bool>(input_rule >> block->refs[0] >> block->refs[1]));
            floorplan.blocks.push_back(*block);
        }
        auto& gap = floorplan.keep_away.emplace_back();
        gap.block_a = a.name;
        gap.block_b = b.name;
        gap.hard = true;
        gap.min_distance_um = mm * 1000;
    }
    return floorplan;
}

}  // namespace

// Only the Python tests read the expected results.
TEST_CASE("Check the copper and placement of a native microboard", "[.microboard]") {
    const char* input = std::getenv("KR_MICROBOARD");
    const char* output = std::getenv("KR_MICROBOARD_REPORT");
    REQUIRE(input != nullptr);
    REQUIRE(output != nullptr);
    const auto pcb = read_kicad_pcb_file(input);
    const auto rules = load_kicad_design_rules(input);
    REQUIRE(rules.find_net_class("Default") != nullptr);
    REQUIRE(pcb.arcs.empty());
    REQUIRE(pcb.zones.empty());
    const auto placement = extract_placement_board(pcb);
    // For a session use the original router input. The placement adapter encloses each
    // roundrect in a rectangle. A routed track can pass close to its rounded corner.
    const char* dsn = std::getenv("KR_MICROBOARD_DSN");
    auto board = dsn && *dsn ? read_dsn(read_file(dsn)) : build_router_board_from_kicad_pcb(pcb, placement, &rules);
    REQUIRE_FALSE(board.boundaries.empty());
    REQUIRE(board.fixed_wires.empty());
    REQUIRE(board.fixed_vias.empty());
    if (dsn && *dsn) check_import(board, pcb);

    const auto candidate = import_copper(board, pcb);

    std::ofstream out(output);
    out << "board\t" << board.layers.size() << '\t' << pcb.segments.size() << '\t' << pcb.vias.size() << '\n';
    for (const auto& v : verify_routes(board, candidate, {})) {
        out << "violation\t" << board.nets.at(v.net_a).name << '\t'
            << (v.net_b < 0 ? "-" : board.nets.at(v.net_b).name) << '\t' << v.what << '\n';
    }
    bool unverified = false;
    const auto partition = extract_connectivity_partition(pcb, &unverified);
    REQUIRE_FALSE(unverified);
    for (const auto& [name, net] : partition) {
        const int ni = board.net_index(name);
        REQUIRE(ni >= 0);
        REQUIRE(board.nets[ni].pads.size() == net.pad_ids.size());
        const std::set<int> groups(net.component_ids.begin(), net.component_ids.end());
        REQUIRE_FALSE(groups.empty());
        CHECK(krtest::copper_connected(board, candidate, ni) == (groups.size() == 1));
        const auto& copper = candidate.nets[ni];
        out << "net\t" << name << '\t' << groups.size() - 1 << '\t' << copper.wires.size()
            << '\t' << copper.vias.size() << '\n';
    }

    // The Copperhead profile permits only through vias. Check that restriction separately.
    if (!pcb.vias.empty()) {
        board.via_span_rules.enforce_drill_pairs = true;
        board.via_span_rules.drill_pairs.emplace_back();
        for (const auto& issue : validate_via_span_rules(board, candidate, board.via_span_rules)) {
            // A library padstack has no net. Count each physical via once.
            if (issue.net < 0) {
                REQUIRE(issue.code == "forbidden_drill_pair");
                continue;
            }
            out << "profile\t" << issue.code << '\t' << board.nets.at(issue.net).name << '\t' << issue.message << '\n';
        }
    }
    auto parts = build_placer_board_from_placement(placement, pcb, &rules);
    const auto floorplan = check_rule(pcb, board, candidate, parts, out);
    PlacerOptions opt;
    opt.courtyard_margin_um = 0;
    for (const auto& v : verify_placement_legality(parts, floorplan, opt).violations) {
        out << "placement\t" << placer_violation_kind_name(v.kind) << '\t' << v.part_a << '\t' << v.part_b << '\n';
    }
    out.close();
    REQUIRE(out.good());
}
