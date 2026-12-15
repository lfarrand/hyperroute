// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

// Build a synthetic KiCad 10 (named-net) PCB with an 8-pin crossed bus (U1 <-> U2),
// a 4-channel crossed resistor array (RN1 between SRC and DST), a twisted differential
// pair (U3 <-> U4), an unswappable lock-pin net, a power rail (GND), plus comments and
// User.Drawings / User.Eco1 / F.SilkS graphics.
std::string build_synthetic_kicad10_pcb() {
    std::ostringstream os;
    os << "(kicad_pcb\n"
       << "\t(version 20260206)\n"
       << "\t(generator \"pcbnew\")\n"
       << "\t(generator_version \"10.0\")\n"
       << "\t# Preserve this exact header comment verbatim!\n"
       << "\t(layers\n"
       << "\t\t(0 \"F.Cu\" signal)\n"
       << "\t\t(2 \"B.Cu\" signal)\n"
       << "\t\t(5 \"F.SilkS\" user \"F.Silkscreen\")\n"
       << "\t\t(17 \"Dwgs.User\" user \"User.Drawings\")\n"
       << "\t\t(19 \"Cmts.User\" user \"User.Comments\")\n"
       << "\t\t(21 \"Eco1.User\" user \"User.Eco1\")\n"
       << "\t\t(23 \"Eco2.User\" user \"User.Eco2\")\n"
       << "\t\t(25 \"Edge.Cuts\" user)\n"
       << "\t)\n";

    // U1 at (10, 10): pads 1..8 vertically spaced 1.0 mm, plus pad 9 (LOCKED) and pad 10 (GND)
    // Connected in REVERSED order to U2 so all 8 pins cross!
    os << "\t(footprint \"Test:DIP10\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 10 10)\n"
       << "\t\t(property \"Reference\" \"U1\")\n"
       << "\t\t(property \"Value\" \"FPGA\")\n";
    for (int i = 0; i < 8; ++i) {
        const int rev_bit = 7 - i;
        os << "\t\t(pad \"" << (i + 1) << "\" smd rect (at 0 " << i
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"D" << rev_bit << "\"))\n";
    }
    os << "\t\t(pad \"9\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"LOCKED_SIG\"))\n"
       << "\t\t(pad \"10\" smd rect (at 0 11) (size 0.5 0.5) (layers \"F.Cu\") (net \"GND\"))\n"
       << "\t)\n";

    // U2 at (30, 10): pads 1..8 in normal order D0..D7, plus pad 9 (LOCKED_SIG) and pad 10 (GND)
    os << "\t(footprint \"Test:DIP10\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 30 10)\n"
       << "\t\t(property \"Reference\" \"U2\")\n"
       << "\t\t(property \"Value\" \"MEM\")\n";
    for (int i = 0; i < 8; ++i) {
        os << "\t\t(pad \"" << (i + 1) << "\" smd rect (at 0 " << i
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"D" << i << "\"))\n";
    }
    os << "\t\t(pad \"9\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"LOCKED_SIG\"))\n"
       << "\t\t(pad \"10\" smd rect (at 0 11) (size 0.5 0.5) (layers \"F.Cu\") (net \"GND\"))\n"
       << "\t)\n";

    // 4-channel resistor array RN1 at (20, 30):
    // channels (1,8), (2,7), (3,6), (4,5) vertically spaced by 1 mm; left pads at x=-1, right at x=+1.
    // Wired reversed (ch0->R3, ch1->R2, ch2->R1, ch3->R0) with SRC on left (x=10) and DST on right (x=30).
    os << "\t(footprint \"Test:R_Array4\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 20 30)\n"
       << "\t\t(property \"Reference\" \"RN1\")\n"
       << "\t\t(property \"Value\" \"33R\")\n";
    const int left_pads[4] = {1, 2, 3, 4};
    const int right_pads[4] = {8, 7, 6, 5};
    for (int c = 0; c < 4; ++c) {
        const int rev = 3 - c;
        os << "\t\t(pad \"" << left_pads[c] << "\" smd rect (at -1 " << c
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"RA_IN" << rev << "\"))\n";
        os << "\t\t(pad \"" << right_pads[c] << "\" smd rect (at 1 " << c
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"RA_OUT" << rev << "\"))\n";
    }
    os << "\t)\n";

    os << "\t(footprint \"Test:HDR4\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 10 30)\n"
       << "\t\t(property \"Reference\" \"J_SRC\")\n"
       << "\t\t(property \"Value\" \"SRC\")\n";
    for (int c = 0; c < 4; ++c) {
        os << "\t\t(pad \"" << (c + 1) << "\" smd rect (at 0 " << c
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"RA_IN" << c << "\"))\n";
    }
    os << "\t)\n";

    os << "\t(footprint \"Test:HDR4\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 30 30)\n"
       << "\t\t(property \"Reference\" \"J_DST\")\n"
       << "\t\t(property \"Value\" \"DST\")\n";
    for (int c = 0; c < 4; ++c) {
        os << "\t\t(pad \"" << (c + 1) << "\" smd rect (at 0 " << c
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"RA_OUT" << c << "\"))\n";
    }
    os << "\t)\n";

    // Twisted differential pair: U3 at (10, 45) has CLK_N at y=0, CLK_P at y=1;
    // U4 at (30, 45) has CLK_P at y=0, CLK_N at y=1 -> crossed!
    os << "\t(footprint \"Test:DIFF2\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 10 45)\n"
       << "\t\t(property \"Reference\" \"U3\")\n"
       << "\t\t(property \"Value\" \"TX\")\n"
       << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CLK_N\"))\n"
       << "\t\t(pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net \"CLK_P\"))\n"
       << "\t)\n"
       << "\t(footprint \"Test:DIFF2\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 30 45)\n"
       << "\t\t(property \"Reference\" \"U4\")\n"
       << "\t\t(property \"Value\" \"RX\")\n"
       << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CLK_P\"))\n"
       << "\t\t(pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net \"CLK_N\"))\n"
       << "\t)\n";

    // Unrelated graphic primitives on F.SilkS / F.Cu (must be ignored by user-layer guide parser)
    os << "\t(gr_line (start 0 0) (end 50 0) (layer \"F.SilkS\"))\n"
       << "\t(gr_line (start 0 5) (end 50 5) (layer \"F.Cu\"))\n"
       << "\t(gr_text \"SILK_LABEL\" (at 20 10) (layer \"F.SilkS\"))\n";

    // User.Drawings chained polyline (given out of order and reversed to verify deterministic chaining)
    os << "\t(gr_line (start 30 10) (end 22 14) (layer \"User.Drawings\"))\n"
       << "\t(gr_line (start 10 10) (end 16 14) (layer \"Dwgs.User\"))\n"
       << "\t(gr_arc (start 16 14) (mid 19 15.5) (end 22 14) (layer \"User.Drawings\"))\n"
       << "\t(gr_text \"net:D0\" (at 19 15) (layer \"User.Drawings\"))\n";

    // User.Eco1 polygon guide with text tag
    os << "\t(gr_poly (pts (xy 10 20) (xy 20 20) (xy 20 25) (xy 10 25)) (layer \"Eco1.User\"))\n"
       << "\t(gr_text \"bus:DDR_BYTE0\" (at 15 22) (layer \"User.Eco1\"))\n";

    // Untagged User.Comments guide connecting LOCKED_SIG endpoints (10,20) -> (30,20)
    os << "\t(gr_line (start 30 20) (end 20 22) (layer \"Cmts.User\"))\n"
       << "\t(gr_line (start 20 22) (end 10 20) (layer \"User.Comments\"))\n";

    // User.1 closed loop of lines + User.2 collinear arc + gr_poly with embedded arc
    os << "\t(gr_line (start 40 40) (end 44 40) (layer \"User.1\"))\n"
       << "\t(gr_line (start 44 40) (end 44 44) (layer \"User.1\"))\n"
       << "\t(gr_line (start 44 44) (end 40 44) (layer \"User.1\"))\n"
       << "\t(gr_line (start 40 44) (end 40 40) (layer \"User.1\"))\n"
       << "\t(gr_arc (start 50 10) (mid 55 10) (end 60 10) (layer \"User.2\"))\n"
       << "\t(gr_poly (pts (xy 50 20) (arc (start 50 20) (mid 52 22) (end 54 20)) (xy 52 18)) (layer \"User.3\"))\n";

    os << ")\n";
    return os.str();
}

// Legacy KiCad 8 numeric-net PCB for testing lossless numeric `(net <id> "<name>")` rewriting.
std::string build_legacy_numeric_pcb() {
    return "(kicad_pcb\r\n"
           "\t(version 20240108)\r\n"
           "\t(generator \"pcbnew\")\r\n"
           "\t(layers\r\n"
           "\t\t(0 \"F.Cu\" signal)\r\n"
           "\t\t(31 \"B.Cu\" signal)\r\n"
           "\t)\r\n"
           "\t(net 0 \"\")\r\n"
           "\t(net 1 \"SIG_A\")\r\n"
           "\t(net 2 \"SIG_B\")\r\n"
           "\t(footprint \"Test:P2\" (layer \"F.Cu\") (at 0 0)\r\n"
           "\t\t(fp_text reference \"U1\" (at 0 0) (layer \"F.SilkS\"))\r\n"
           "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 2 \"SIG_B\"))\r\n"
           "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG_A\"))\r\n"
           "\t\t(pad \"3\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\"))\r\n"
           "\t)\r\n"
           "\t(footprint \"Test:P2\" (layer \"F.Cu\") (at 10 0)\r\n"
           "\t\t(fp_text reference \"U2\" (at 0 0) (layer \"F.SilkS\"))\r\n"
           "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG_A\"))\r\n"
           "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net 2 \"SIG_B\"))\r\n"
           "\t)\r\n"
           ")\r\n";
}

bool same_bus_plan(const BusPlan& a, const BusPlan& b) {
    if (a.clusters.size() != b.clusters.size()) return false;
    if (a.unclustered_nets != b.unclustered_nets) return false;
    if (a.filtered_power_nets != b.filtered_power_nets) return false;
    for (std::size_t i = 0; i < a.clusters.size(); ++i) {
        const auto& ca = a.clusters[i];
        const auto& cb = b.clusters[i];
        if (ca.name != cb.name || ca.members.size() != cb.members.size()) return false;
        if (ca.middle_out_order != cb.middle_out_order) return false;
        if (ca.endpoint_inversions_before != cb.endpoint_inversions_before ||
            ca.endpoint_inversions_after != cb.endpoint_inversions_after ||
            ca.same_layer_crossings_before != cb.same_layer_crossings_before ||
            ca.same_layer_crossings_after != cb.same_layer_crossings_after) {
            return false;
        }
        for (std::size_t j = 0; j < ca.members.size(); ++j) {
            if (ca.members[j].net_name != cb.members[j].net_name ||
                ca.members[j].lane_index != cb.members[j].lane_index ||
                ca.members[j].route_order != cb.members[j].route_order ||
                ca.members[j].assigned_layer != cb.members[j].assigned_layer ||
                std::abs(ca.members[j].lane_offset_um - cb.members[j].lane_offset_um) > 1e-6) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

TEST_CASE("Bus clustering detects 16-bit bus, middle-out order, parallel lanes, stub swaps, and determinism",
          "[bus_guidance]") {
    std::vector<BusNetInput> nets;
    // 16-bit horizontal bus DATA0..DATA15 from x=10mm to x=40mm, pitch 800 um,
    // with intentional local pairwise crossings (swap adjacent pairs at end) to test stub layer swap!
    for (int i = 0; i < 16; ++i) {
        BusNetInput n;
        n.net_id = i + 1;
        n.net_name = "DATA_" + std::to_string(i);
        n.track_width_um = 150.0;
        n.clearance_um = 150.0;
        const double y_start = 10000.0 + static_cast<double>(i) * 800.0;
        // Cross pairs (0,1), (2,3), (4,5) at the destination end.
        const int end_slot = (i < 6) ? (i ^ 1) : i;
        const double y_end = 10000.0 + static_cast<double>(end_slot) * 800.0;
        n.pads.push_back({"U1", std::to_string(i + 1), {10000.0, y_start}, 0});
        n.pads.push_back({"U2", std::to_string(i + 1), {40000.0, y_end}, 0});
        // Add an intermediate termination tap on DATA_0 to verify >2-pin bus support.
        if (i == 0) {
            n.pads.push_back({"R_TERM", "1", {25000.0, y_start}, 0});
        }
        nets.push_back(std::move(n));
    }

    // Power/ground rails that must be filtered out.
    nets.push_back({100, "GND", 300.0, 200.0, {{"U1", "G1", {10000.0, 10000.0}, 0}, {"U2", "G1", {40000.0, 10000.0}, 0}}});
    nets.push_back({101, "+3V3", 300.0, 200.0, {{"U1", "P1", {10000.0, 10800.0}, 0}, {"U2", "P1", {40000.0, 10800.0}, 0}}});
    nets.push_back({102, "/PWR/VCC_IO", 300.0, 200.0, {{"U1", "P2", {10000.0, 11600.0}, 0}, {"U2", "P2", {40000.0, 11600.0}, 0}}});
    nets.push_back({103, "CORE_GND", 300.0, 200.0, {{"U1", "P3", {10000.0, 12400.0}, 0}, {"U2", "P3", {40000.0, 12400.0}, 0}}});

    // Unrelated nets far away / orthogonal that must stay unclustered.
    nets.push_back({200, "LED_STAT", 150.0, 150.0, {{"U1", "L1", {5000.0, 50000.0}, 0}, {"D1", "1", {5000.0, 80000.0}, 0}}});
    nets.push_back({201, "RESET_N", 150.0, 150.0, {{"SW1", "1", {60000.0, 10000.0}, 0}, {"U1", "RST", {60000.0, 40000.0}, 0}}});
    nets.push_back({202, "SINGLE_PAD", 150.0, 150.0, {{"TP1", "1", {20000.0, 20000.0}, 0}}});
    nets.push_back({203, "ZERO_LEN", 150.0, 150.0, {{"TP2", "1", {20000.0, 20000.0}, 0}, {"TP2", "2", {20000.0, 20000.0}, 0}}});

    BusClusterOptions opt;
    opt.endpoint_radius_um = 2000.0;
    opt.corridor_waypoints = 5;

    BusPlan run1 = cluster_buses(nets, opt);

    // Reverse and permute input net order & pad order -> result MUST be 100% identical!
    std::vector<BusNetInput> permuted = nets;
    std::reverse(permuted.begin(), permuted.end());
    for (auto& n : permuted) std::reverse(n.pads.begin(), n.pads.end());
    BusPlan run2 = cluster_buses(permuted, opt);

    REQUIRE(same_bus_plan(run1, run2));
    REQUIRE(run1.clusters.size() == 1);
    REQUIRE(run1.filtered_power_nets.size() == 4);
    REQUIRE(run1.unclustered_nets.size() == 4);

    BusCluster& bus = run1.clusters[0];
    REQUIRE(bus.name == "DATA");
    REQUIRE(bus.members.size() == 16);
    REQUIRE(bus.centerline_um.size() == 5);
    REQUIRE(bus.lane_pitch_um == Approx(300.0));
    REQUIRE(bus.endpoint_inversions_before == 3);
    REQUIRE(bus.segment_crossings_before == 3);
    REQUIRE(bus.total_euclidean_before_um > 0.0);
    REQUIRE(bus.total_manhattan_after_um > 0.0);

    // Verify middle-out routing order: for 16 lanes, mid = 7 -> 7, 8, 6, 9, 5, 10, ...
    REQUIRE(bus.middle_out_order.size() == 16);
    CHECK(bus.middle_out_order[0] == 7);
    CHECK(bus.middle_out_order[1] == 8);
    CHECK(bus.middle_out_order[2] == 6);
    CHECK(bus.middle_out_order[3] == 9);
    CHECK(bus.members[7].route_order == 0);
    CHECK(bus.members[8].route_order == 1);

    // Parallel lane offsets spaced strictly by lane_pitch_um (300 um).
    for (std::size_t i = 1; i < bus.members.size(); ++i) {
        CHECK(bus.members[i].lane_offset_um - bus.members[i - 1].lane_offset_um == Approx(300.0));
        CHECK(bus.members[i].lane_waypoints_um.size() >= 3);
    }

    // Intermediate tap on DATA_0 preserved.
    auto it_d0 = std::find_if(bus.members.begin(), bus.members.end(),
                              [](const BusMember& m) { return m.net_name == "DATA_0"; });
    REQUIRE(it_d0 != bus.members.end());
    CHECK(it_d0->tap_positions_um.size() == 1);

    // Neighbour-attraction cost: on-lane at target pitch < off-lane or overlapping neighbour.
    const BusMember& m7 = bus.members[7];
    const BusMember& m8 = bus.members[8];
    const Vec2 on_lane = m8.lane_waypoints_um[2];
    const Vec2 far_off = {on_lane.x, on_lane.y + 1500.0};
    const double cost_on = bus_neighbour_attraction_cost(on_lane, m8, bus, {m7.lane_waypoints_um});
    const double cost_off = bus_neighbour_attraction_cost(far_off, m8, bus, {m7.lane_waypoints_um});
    CHECK(cost_on == Approx(0.0).margin(1e-6));
    CHECK(cost_off > cost_on);

    // Pre-route stub layer-swap optimizer eliminates all 3 same-layer crossings on a 2-layer stack!
    CHECK(bus.same_layer_crossings_before == 3);
    optimize_bus_stub_layers(bus, {0, 1});
    CHECK(bus.same_layer_crossings_after == 0);
    CHECK(bus.vias_saved_estimate == 6);
    CHECK(!bus.stub_layer_swaps.empty());

    // Also test pairwise stub swap when layers are initially mixed in the wrong order!
    BusCluster mixed_bus = run2.clusters[0];
    // Assign layers so crossing pairs share the same layer: (0,1)->layer 0, (2,3)->layer 1
    mixed_bus.members[0].assigned_layer = 0;
    mixed_bus.members[1].assigned_layer = 0;
    mixed_bus.members[2].assigned_layer = 1;
    mixed_bus.members[3].assigned_layer = 1;
    // Swap layer between 1 (layer 0) and 2 (layer 1) resolves BOTH crossings in one pairwise swap!
    optimize_bus_stub_layers(mixed_bus, {0, 1});
    CHECK(mixed_bus.same_layer_crossings_after == 0);
    CHECK(!mixed_bus.stub_layer_swaps.empty());
    CHECK(!mixed_bus.stub_layer_swaps.front().net_b.empty());
}

TEST_CASE("Bus clustering works on Specctra Board model and filters power rails", "[bus_guidance]") {
    krtest::BoardSpec spec;
    spec.w = 40000;
    spec.h = 20000;
    spec.layers = 2;
    for (int i = 0; i < 4; ++i) {
        spec.comps.push_back({"SMD1", "A" + std::to_string(i), 5000.0, 5000.0 + i * 1000.0});
        spec.comps.push_back({"SMD1", "B" + std::to_string(i), 30000.0, 5000.0 + i * 1000.0});
        spec.nets.push_back({"SPI_" + std::to_string(i), {"A" + std::to_string(i) + "-1", "B" + std::to_string(i) + "-1"}});
    }
    spec.comps.push_back({"SMD1", "G1", 5000.0, 15000.0});
    spec.comps.push_back({"SMD1", "G2", 30000.0, 15000.0});
    spec.nets.push_back({"GND", {"G1-1", "G2-1"}});

    Board board = read_dsn(krtest::make_dsn(spec));
    BusPlan plan = cluster_buses(board);
    REQUIRE(plan.clusters.size() == 1);
    CHECK(plan.clusters[0].members.size() == 4);
    CHECK(plan.clusters[0].name == "SPI");
    CHECK(std::find(plan.filtered_power_nets.begin(), plan.filtered_power_nets.end(), "GND") !=
          plan.filtered_power_nets.end());
}

TEST_CASE("User-layer guide polyline parsing, chaining, tagging, sampling, and corridor penalties",
          "[bus_guidance]") {
    CHECK(canonical_user_layer_name("Dwgs.User") == "User.Drawings");
    CHECK(canonical_user_layer_name("User.Drawings") == "User.Drawings");
    CHECK(canonical_user_layer_name("Cmts.User") == "User.Comments");
    CHECK(canonical_user_layer_name("Eco1.User") == "User.Eco1");
    CHECK(canonical_user_layer_name("Eco2.User") == "User.Eco2");
    CHECK(canonical_user_layer_name("User.5") == "User.5");
    CHECK(!is_user_guide_layer("F.Cu"));
    CHECK(!is_user_guide_layer("F.SilkS"));
    CHECK(!is_user_guide_layer("User.10"));

    const std::string pcb_text = build_synthetic_kicad10_pcb();
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // Test warning when a non-user layer is explicitly requested alongside valid layers.
    GuideParseOptions filter_opt;
    filter_opt.layers = {"User.Drawings", "F.SilkS"};
    std::vector<std::string> warnings;
    auto filtered = parse_user_guide_polylines(pcb_text, filter_opt, &warnings);
    CHECK(filtered.size() == 1);
    CHECK(!warnings.empty());
    CHECK(parse_user_guide_polylines("   ").empty());

    // Parse all standard User.* layers (F.SilkS and F.Cu graphics must be ignored).
    auto guides = parse_user_guide_polylines(pcb_text);
    REQUIRE(guides.size() == 6);
    for (const auto& g : guides) {
        CHECK(is_user_guide_layer(g.layer));
        CHECK(g.pts_um.size() >= 2);
        CHECK(g.total_length_um > 0.0);
    }

    // Verify User.Drawings chain: (10,10)->(16,14)->arc(8 segs)->(22,14)->(30,10) in mm => um!
    auto it_dwg = std::find_if(guides.begin(), guides.end(),
                               [](const GuidePolyline& g) { return g.layer == "User.Drawings"; });
    REQUIRE(it_dwg != guides.end());
    CHECK(!it_dwg->closed);
    CHECK(it_dwg->tag == "net:D0");
    CHECK(it_dwg->matched_net == "D0");
    CHECK(it_dwg->pts_um.front().x == Approx(10000.0));
    CHECK(it_dwg->pts_um.front().y == Approx(10000.0));
    CHECK(it_dwg->pts_um.back().x == Approx(30000.0));
    CHECK(it_dwg->pts_um.back().y == Approx(10000.0));
    CHECK(it_dwg->pts_um.size() == 11);  // 2 line endpoints + 8-segment arc

    // Verify User.Eco1 polygon + bus tag.
    auto it_eco = std::find_if(guides.begin(), guides.end(),
                               [](const GuidePolyline& g) { return g.layer == "User.Eco1"; });
    REQUIRE(it_eco != guides.end());
    CHECK(it_eco->closed);
    CHECK(it_eco->tag == "bus:DDR_BYTE0");
    CHECK(it_eco->matched_net == "DDR_BYTE0");

    // Verify User.1 closed loop chained from 4 gr_line segments.
    auto it_u1 = std::find_if(guides.begin(), guides.end(),
                              [](const GuidePolyline& g) { return g.layer == "User.1"; });
    REQUIRE(it_u1 != guides.end());
    CHECK(it_u1->closed);
    CHECK(it_u1->pts_um.size() == 4);

    // Match untagged User.Comments guide to LOCKED_SIG via nearest pad-pair endpoints!
    auto it_cmt = std::find_if(guides.begin(), guides.end(),
                               [](const GuidePolyline& g) { return g.layer == "User.Comments"; });
    REQUIRE(it_cmt != guides.end());
    CHECK(it_cmt->matched_net.empty());
    match_guides_to_pcb(guides, pcb, 1000.0);
    it_cmt = std::find_if(guides.begin(), guides.end(),
                          [](const GuidePolyline& g) { return g.layer == "User.Comments"; });
    REQUIRE(it_cmt != guides.end());
    CHECK(it_cmt->matched_net == "LOCKED_SIG");

    // Waypoint sampling along User.Drawings guide.
    const auto waypoints = sample_guide_waypoints(*it_dwg, 2000.0);
    REQUIRE(waypoints.size() > it_dwg->pts_um.size());
    CHECK(waypoints.front().x == Approx(10000.0));
    CHECK(waypoints.back().x == Approx(30000.0));

    // Soft vs Hard corridor distance scoring and monotone forward step scoring.
    GuideCorridorOptions soft_opt;
    soft_opt.mode = GuideCorridorMode::Soft;
    soft_opt.half_width_um = 500.0;
    soft_opt.soft_weight_per_um = 0.02;

    const auto inside = evaluate_guide_corridor_cost({10000.0, 10200.0}, *it_dwg, soft_opt);
    CHECK(inside.allowed);
    CHECK(inside.penalty == Approx(0.0));

    const auto outside_soft = evaluate_guide_corridor_cost({10000.0, 8000.0}, *it_dwg, soft_opt);
    CHECK(outside_soft.allowed);
    CHECK(outside_soft.dist_um == Approx(2000.0));
    CHECK(outside_soft.penalty == Approx((2000.0 - 500.0) * 0.02));

    GuideCorridorOptions hard_opt = soft_opt;
    hard_opt.mode = GuideCorridorMode::Hard;
    hard_opt.hard_limit_um = 1000.0;
    const auto outside_hard = evaluate_guide_corridor_cost({10000.0, 8000.0}, *it_dwg, hard_opt);
    CHECK(!outside_hard.allowed);
    CHECK(outside_hard.penalty >= 1e11);

    // Step progression: moving forward pays no backtrack penalty; moving backward does.
    const auto fwd_step = evaluate_guide_step_cost({10000.0, 10000.0}, {13000.0, 12000.0}, *it_dwg, soft_opt);
    const auto bwd_step = evaluate_guide_step_cost({13000.0, 12000.0}, {10000.0, 10000.0}, *it_dwg, soft_opt);
    CHECK(fwd_step.allowed);
    CHECK(bwd_step.allowed);
    CHECK(bwd_step.penalty > fwd_step.penalty);
}

TEST_CASE("Exact integer Hungarian assignment handles square, rectangular, and invalid matrices",
          "[bus_guidance]") {
    CHECK(solve_hungarian({}).assignment.empty());
    CHECK(solve_hungarian({{}, {}}).assignment.size() == 2);
    CHECK_THROWS_AS(solve_hungarian({{1, 2}, {3}}), std::invalid_argument);

    // Classic 4x4 assignment: optimal = 14 (0->1:2, 1->0:3, 2->3:4, 3->2:5)
    const std::vector<std::vector<std::int64_t>> sq = {
        {9, 2, 7, 8},
        {3, 4, 3, 7},
        {5, 8, 9, 4},
        {7, 6, 5, 9},
    };
    const auto res_sq = solve_hungarian(sq);
    REQUIRE(res_sq.assignment == std::vector<int>({1, 0, 3, 2}));
    CHECK(res_sq.total_cost == 14);

    // Rectangular R < C (2x4)
    const std::vector<std::vector<std::int64_t>> wide = {
        {10, 1, 9, 8},
        {7, 5, 2, 6},
    };
    const auto res_wide = solve_hungarian(wide);
    REQUIRE(res_wide.assignment == std::vector<int>({1, 2}));
    CHECK(res_wide.total_cost == 3);

    // Rectangular R > C (4x2)
    const std::vector<std::vector<std::int64_t>> tall = {
        {10, 7},
        {1, 5},
        {9, 2},
        {8, 6},
    };
    const auto res_tall = solve_hungarian(tall);
    REQUIRE(res_tall.assignment == std::vector<int>({-1, 0, 1, -1}));
    CHECK(res_tall.total_cost == 3);
}

TEST_CASE("Allow-listed Hungarian pin swapper eliminates crossings, refuses unlisted pins, emits ECO JSON, and rewrites KiCad PCB losslessly",
          "[bus_guidance]") {
    const std::string pcb_text = build_synthetic_kicad10_pcb();
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    std::vector<SwappablePinGroup> groups;

    // 1. 8-pin allow-listed FPGA bank on U1 (pads 1..8 only; pad 9 LOCKED_SIG and pad 10 GND excluded!)
    SwappablePinGroup bank;
    bank.name = "U1_BANK0_DATA";
    bank.kind = SwapGroupKind::PinGroup;
    bank.ref = "U1";
    bank.pads = {"1", "2", "3", "4", "5", "6", "7", "8"};
    groups.push_back(bank);

    // 2. 4-channel resistor array RN1
    SwappablePinGroup rarr;
    rarr.name = "RN1_CHANNELS";
    rarr.kind = SwapGroupKind::ChannelGroup;
    rarr.ref = "RN1";
    rarr.channel_pairs = {{"1", "8"}, {"2", "7"}, {"3", "6"}, {"4", "5"}};
    rarr.allow_channel_flip = true;
    groups.push_back(rarr);

    // 3. Allow-listed diff-pair polarity swap on U3 (pads 1, 2)
    SwappablePinGroup dp;
    dp.name = "U3_CLK_DIFF";
    dp.kind = SwapGroupKind::DiffPairPolarity;
    dp.ref = "U3";
    dp.pads = {"1", "2"};
    groups.push_back(dp);

    // 4. Invalid / refused edge cases:
    //    - Power pin accidentally put in a group (refused!)
    //    - Unknown footprint (refused!)
    //    - Invalid DiffPairPolarity with 3 pads (refused!)
    //    - Duplicate / already-claimed pad (refused!)
    SwappablePinGroup bad_power{"BAD_POWER", SwapGroupKind::PinGroup, "U1", {"10", "1", "1", "99"}, {}, false};
    SwappablePinGroup bad_fp{"MISSING_FP", SwapGroupKind::PinGroup, "U999", {"1", "2"}, {}, false};
    SwappablePinGroup bad_dp{"BAD_DP", SwapGroupKind::DiffPairPolarity, "U4", {"1", "2", "3"}, {}, false};
    groups.push_back(bad_power);
    groups.push_back(bad_fp);
    groups.push_back(bad_dp);

    PinSwapOptions opt;
    // Explicitly attempt to swap non-allow-listed pad U1.9 (LOCKED_SIG) -> must be refused!
    opt.requested_candidate_pads.push_back({"U1", "9"});
    opt.requested_candidate_pads.push_back({"U2", "1"});

    const PinSwapPlan plan1 = optimize_pin_swaps(pcb, groups, opt);
    const PinSwapPlan plan2 = optimize_pin_swaps(pcb, groups, opt);

    // Determinism of ECO JSON output.
    const std::string eco1 = format_pin_swap_eco_json(plan1);
    const std::string eco2 = format_pin_swap_eco_json(plan2);
    REQUIRE(eco1 == eco2);

    // Crossings dropped from positive to ZERO, wirelength strictly reduced!
    CHECK(plan1.crossings_before > 0);
    CHECK(plan1.crossings_after == 0);
    CHECK(plan1.wirelength_after_um < plan1.wirelength_before_um);
    CHECK(plan1.wirelength_delta_um < 0.0);
    CHECK(!plan1.swaps.empty());

    // Non-allow-listed pins U1.9 and U2.1 and power pin U1.10 MUST be refused and NEVER swapped.
    CHECK(plan1.refusals.size() >= 5);
    for (const auto& sw : plan1.swaps) {
        CHECK_FALSE((sw.ref == "U1" && (sw.pad_a == "9" || sw.pad_b == "9" || sw.pad_a == "10" || sw.pad_b == "10")));
        CHECK(sw.ref != "U2");
        CHECK(sw.ref != "U4");
    }

    // Verify ECO JSON schema fields.
    CHECK_THAT(eco1, ContainsSubstring("\"schema_version\": 1"));
    CHECK_THAT(eco1, ContainsSubstring("\"pad_a\""));
    CHECK_THAT(eco1, ContainsSubstring("\"old_net_a\""));
    CHECK_THAT(eco1, ContainsSubstring("\"new_net_a\""));
    CHECK_THAT(eco1, ContainsSubstring("\"pad_b\""));
    CHECK_THAT(eco1, ContainsSubstring("\"old_net_b\""));
    CHECK_THAT(eco1, ContainsSubstring("\"new_net_b\""));
    CHECK_THAT(eco1, ContainsSubstring("\"wirelength_delta_um\""));
    CHECK_THAT(eco1, ContainsSubstring("\"crossings_before\""));
    CHECK_THAT(eco1, ContainsSubstring("\"crossings_after\""));
    CHECK_THAT(eco1, ContainsSubstring("\"refusals\""));

    // Apply swaps losslessly to .kicad_pcb text!
    std::vector<std::string> apply_warnings;
    const std::string rewritten = apply_pin_swaps_to_pcb_text(pcb_text, plan1, &apply_warnings);
    CHECK(apply_warnings.empty());
    CHECK(rewritten != pcb_text);

    // Unrelated header comment and non-swapped footprint blocks must be preserved byte-for-byte!
    CHECK_THAT(rewritten, ContainsSubstring("# Preserve this exact header comment verbatim!"));
    CHECK_THAT(rewritten, ContainsSubstring("(pad \"9\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"LOCKED_SIG\"))"));
    CHECK_THAT(rewritten, ContainsSubstring("(pad \"10\" smd rect (at 0 11) (size 0.5 0.5) (layers \"F.Cu\") (net \"GND\"))"));
    const std::size_t u2_orig = pcb_text.find("(footprint \"Test:DIP10\"\n\t\t(layer \"F.Cu\")\n\t\t(at 30 10)");
    const std::size_t u2_new = rewritten.find("(footprint \"Test:DIP10\"\n\t\t(layer \"F.Cu\")\n\t\t(at 30 10)");
    REQUIRE(u2_orig != std::string::npos);
    REQUIRE(u2_new != std::string::npos);
    const std::size_t u2_end_orig = pcb_text.find("\t)\n", u2_orig);
    const std::size_t u2_end_new = rewritten.find("\t)\n", u2_new);
    CHECK(pcb_text.substr(u2_orig, u2_end_orig - u2_orig) ==
          rewritten.substr(u2_new, u2_end_new - u2_new));

    // Re-parse rewritten .kicad_pcb cleanly with read_kicad_pcb() and verify every swapped pad net!
    const KiCadPcb reparsed = read_kicad_pcb(rewritten);
    for (int i = 0; i < 8; ++i) {
        const auto* pad = reparsed.find_pad("U1", std::to_string(i + 1));
        REQUIRE(pad != nullptr);
        CHECK(pad->net_name == "D" + std::to_string(i));
    }
    CHECK(reparsed.find_pad("U1", "9")->net_name == "LOCKED_SIG");
    CHECK(reparsed.find_pad("U1", "10")->net_name == "GND");
    // U3 diff-pair polarity swapped atomically: pad 1 -> CLK_P, pad 2 -> CLK_N!
    CHECK(reparsed.find_pad("U3", "1")->net_name == "CLK_P");
    CHECK(reparsed.find_pad("U3", "2")->net_name == "CLK_N");
    // RN1 channels uncrossed!
    CHECK(reparsed.find_pad("RN1", "1")->net_name == "RA_IN0");
    CHECK(reparsed.find_pad("RN1", "8")->net_name == "RA_OUT0");
    CHECK(reparsed.find_pad("RN1", "4")->net_name == "RA_IN3");
    CHECK(reparsed.find_pad("RN1", "5")->net_name == "RA_OUT3");

    // Re-running optimizer on the already-optimal board makes zero swaps and preserves text byte-identically!
    const PinSwapPlan optimal_again = optimize_pin_swaps(reparsed, {bank, rarr, dp});
    CHECK(optimal_again.swaps.empty());
    CHECK(optimal_again.crossings_before == 0);
    CHECK(optimal_again.crossings_after == 0);
    CHECK(apply_pin_swaps_to_pcb_text(rewritten, optimal_again) == rewritten);
}

TEST_CASE("Lossless .kicad_pcb pad-net rewriter supports legacy numeric nets and CRLF preservation",
          "[bus_guidance]") {
    const std::string legacy = build_legacy_numeric_pcb();
    const KiCadPcb pcb = read_kicad_pcb(legacy);

    SwappablePinGroup g{"U1_PAIR", SwapGroupKind::PinGroup, "U1", {"1", "2"}, {}, false};
    const PinSwapPlan plan = optimize_pin_swaps(pcb, {g});
    REQUIRE(plan.crossings_before == 1);
    REQUIRE(plan.crossings_after == 0);
    REQUIRE(plan.swaps.size() == 1);

    std::vector<std::string> warnings;
    const std::string rewritten = apply_pin_swaps_to_pcb_text(legacy, plan, &warnings);
    CHECK(warnings.empty());
    CHECK_THAT(rewritten, ContainsSubstring("\r\n"));
    CHECK_THAT(rewritten, ContainsSubstring("(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG_A\"))"));
    CHECK_THAT(rewritten, ContainsSubstring("(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net 2 \"SIG_B\"))"));

    const KiCadPcb reparsed = read_kicad_pcb(rewritten);
    CHECK(reparsed.find_pad("U1", "1")->net_name == "SIG_A");
    CHECK(reparsed.find_pad("U1", "2")->net_name == "SIG_B");

    // Verify inserting a net onto a previously unconnected pad ("3") and warning on unknown net/pad.
    PinSwapPlan manual;
    manual.final_assignments.push_back({"U1", "3", "", "SIG_A"});
    manual.final_assignments.push_back({"U1", "99", "SIG_A", "SIG_B"});
    manual.final_assignments.push_back({"U1", "1", "SIG_A", "NO_SUCH_NET"});
    warnings.clear();
    const std::string patched = apply_pin_swaps_to_pcb_text(legacy, manual, &warnings);
    CHECK(warnings.size() >= 2);
    CHECK_THAT(patched, ContainsSubstring("(pad \"3\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG_A\"))"));

    // Verify channel-flip resistor array swap when left/right nets enter from opposite sides.
    const std::string flipped_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal))\n"
        "\t(footprint \"R2\" (layer \"F.Cu\") (at 20 10)\n"
        "\t\t(property \"Reference\" \"RN2\")\n"
        "\t\t(pad \"1\" smd rect (at -2 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"RIGHT_0\"))\n"
        "\t\t(pad \"4\" smd rect (at 2 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"LEFT_0\"))\n"
        "\t\t(pad \"2\" smd rect (at -2 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"RIGHT_1\"))\n"
        "\t\t(pad \"3\" smd rect (at 2 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"LEFT_1\"))\n"
        "\t)\n"
        "\t(footprint \"H2\" (layer \"F.Cu\") (at 5 10)\n"
        "\t\t(property \"Reference\" \"JL\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"LEFT_0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"LEFT_1\"))\n"
        "\t)\n"
        "\t(footprint \"H2\" (layer \"F.Cu\") (at 35 10)\n"
        "\t\t(property \"Reference\" \"JR\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"RIGHT_0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"RIGHT_1\"))\n"
        "\t)\n"
        ")\n";
    const KiCadPcb flip_pcb = read_kicad_pcb(flipped_pcb_text);
    SwappablePinGroup ch_flip;
    ch_flip.name = "RN2_FLIP";
    ch_flip.kind = SwapGroupKind::ChannelGroup;
    ch_flip.ref = "RN2";
    ch_flip.channel_pairs = {{"1", "4"}, {"2", "3"}};
    ch_flip.allow_channel_flip = true;
    const PinSwapPlan flip_plan = optimize_pin_swaps(flip_pcb, {ch_flip});
    REQUIRE(flip_plan.wirelength_after_um < flip_plan.wirelength_before_um);
    REQUIRE(flip_plan.swaps.size() == 2);
    const KiCadPcb flip_reparsed = read_kicad_pcb(apply_pin_swaps_to_pcb_text(flipped_pcb_text, flip_plan));
    CHECK(flip_reparsed.find_pad("RN2", "1")->net_name == "LEFT_0");
    CHECK(flip_reparsed.find_pad("RN2", "4")->net_name == "RIGHT_0");
    CHECK(flip_reparsed.find_pad("RN2", "2")->net_name == "LEFT_1");
    CHECK(flip_reparsed.find_pad("RN2", "3")->net_name == "RIGHT_1");
}

TEST_CASE("Real corpus smoke test: deterministic DDR3 bus clustering on fb_t2q_fresh.kicad_pcb",
          "[bus_guidance][corpus]") {
    const fs::path pcb_path = fs::path(KR_SOURCE_DIR) / "bench" / "corpus" / "krt" / "fb_t2q_fresh.kicad_pcb";
    REQUIRE(fs::exists(pcb_path));

    const KiCadPcb pcb = read_kicad_pcb_file(pcb_path.string());
    REQUIRE(!pcb.footprints.empty());
    REQUIRE(!pcb.nets.empty());

    BusClusterOptions opt;
    opt.endpoint_radius_um = 3500.0;
    opt.min_cluster_size = 3;

    const BusPlan plan1 = cluster_buses(pcb, opt);
    const BusPlan plan2 = cluster_buses(pcb, opt);

    REQUIRE(same_bus_plan(plan1, plan2));
    REQUIRE(!plan1.clusters.empty());

    // Power/ground/reference rails must be filtered out of DDR3 signal clusters.
    CHECK(std::find(plan1.filtered_power_nets.begin(), plan1.filtered_power_nets.end(), "GND") !=
          plan1.filtered_power_nets.end());
    CHECK(std::find(plan1.filtered_power_nets.begin(), plan1.filtered_power_nets.end(), "VCC-DRAM") !=
          plan1.filtered_power_nets.end());
    CHECK(std::find(plan1.filtered_power_nets.begin(), plan1.filtered_power_nets.end(), "/DDR3 16x1/SVREF") !=
          plan1.filtered_power_nets.end());

    // Count total clustered DDR3 signal nets between Allwinner H3 (U1) and DDR3 (DU1).
    std::size_t total_clustered = 0;
    bool found_sdq = false;
    bool found_sa = false;
    for (const auto& c : plan1.clusters) {
        total_clustered += c.members.size();
        CHECK(c.centerline_um.size() == opt.corridor_waypoints);
        CHECK(c.middle_out_order.size() == c.members.size());
        for (const auto& m : c.members) {
            if (m.net_name.find("SDQ") != std::string::npos) found_sdq = true;
            if (m.net_name.find("SA") != std::string::npos) found_sa = true;
            CHECK(m.net_name != "GND");
            CHECK(m.net_name != "VCC-DRAM");
            CHECK(m.net_name.find("ZQ") == std::string::npos);
        }
    }
    CHECK(found_sdq);
    CHECK(found_sa);
    CHECK(total_clustered >= 30);

    // Pre-route stub layer optimization across 4 layers reduces same-layer DDR3 crossings cleanly.
    BusCluster ddr_bus = plan1.clusters[0];
    if (ddr_bus.same_layer_crossings_before > 0) {
        optimize_bus_stub_layers(ddr_bus, {0, 1, 2, 3});
        CHECK(ddr_bus.same_layer_crossings_after < ddr_bus.same_layer_crossings_before);
        CHECK(ddr_bus.vias_saved_estimate > 0);
    }
}
