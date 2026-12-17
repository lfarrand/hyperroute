// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>
#include <set>

#include "kr/audit_report.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/place_route_loop.hpp"
#include "route_checks.hpp"

using namespace kr;

// The Python tests supply only a board and its project. Keep the expected results out of this process.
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

    // Submit all tracks and vias from the KiCad board as
    // the candidate route so verify_routes checks them against the pads and each other.
    RouteResult candidate;
    candidate.nets.resize(board.nets.size());
    auto flip = [](Vec2 p) { return Vec2{p.x, -p.y}; };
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
    const auto parts = build_placer_board_from_placement(placement, pcb, &rules);
    PlacerOptions opt;
    opt.courtyard_margin_um = 0;
    for (const auto& v : verify_placement_legality(parts, {}, opt).violations) {
        out << "placement\t" << placer_violation_kind_name(v.kind) << '\t' << v.part_a << '\t' << v.part_b << '\n';
    }
    out.close();
    REQUIRE(out.good());
}
